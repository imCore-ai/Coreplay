#include "Link.h"
#include "Playlist.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QMouseEvent>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QStyledItemDelegate>
#include <QScrollBar>
#include <QSettings>
#include <QWheelEvent>
#include <QTextStream>
#include <algorithm>
#include <cmath>

#include "Thumbnailer.h"
#include "seq/Sequence.h"

namespace {
const QStringList kMovieExt = {
    "mp4", "m4v", "mov", "qt", "mkv", "webm", "avi", "wmv", "asf", "flv", "mxf", "mts", "m2ts", "ts",
    "mpg", "mpeg", "m2v", "vob", "3gp", "ogv", "dv", "y4m", "r3d", "braw", "gif", "apng", "hevc",
    "h264", "h265", "264", "265", "ivf", "nut", "rm", "rmvb", "mp3", "wav", "flac", "aac", "m4a",
    "ogg", "opus", "wma", "aiff", "aif", "ac3", "eac3", "dts", "mka", "m3u8"};

QString labelFor(const QString& path) {
    if (SequenceScanner::isImageFile(path)) return SequenceScanner::scan(path).displayName();
    return QFileInfo(path).fileName();
}

enum Role { PathRole = Qt::UserRole, CurrentRole = Qt::UserRole + 1, SegRole = Qt::UserRole + 3, IdRole = Qt::UserRole + 4 };
// A block is a filmstrip, as in QuickTime Player: as wide as the clip is long (at the
// shelf's zoom), filled with frames from along it. The height never changes.
constexpr int kStripH = 64, kBlockH = 72, kMinBlockW = 48;
constexpr double kUnknownLength = 5.0;   // seconds, until a clip's length is known

QString clock(double s) {
    s = std::max(0.0, s);
    const int t = int(std::floor(s));
    const int cs = std::min(99, int(std::lround((s - t) * 100)));
    return t >= 3600 ? QString("%1:%2:%3").arg(t / 3600).arg(t / 60 % 60, 2, 10, QChar('0')).arg(t % 60, 2, 10, QChar('0'))
                     : QString("%1:%2.%3").arg(t / 60).arg(t % 60, 2, 10, QChar('0')).arg(cs, 2, 10, QChar('0'));
}

class BlockDelegate : public QStyledItemDelegate {
public:
    explicit BlockDelegate(Playlist* pl) : QStyledItemDelegate(pl), pl_(pl) {}
    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex& idx) const override {
        return {pl_->blockWidth(idx.row()), kBlockH};
    }
    void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& idx) const override {
        pl_->paintBlock(p, opt.rect, idx.row(), opt.state & QStyle::State_Selected);
    }

private:
    Playlist* pl_;
};
}  // namespace

Playlist::Playlist(QWidget* parent) : QListWidget(parent) {
    setSelectionMode(QAbstractItemView::ExtendedSelection);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::MoveAction);
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(true);
    // A shelf: filmstrips side by side along the bottom, scrolled sideways.
    setViewMode(QListView::ListMode);
    setFlow(QListView::LeftToRight);
    setWrapping(false);
    setUniformItemSizes(false);
    setSpacing(1);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    setItemDelegate(new BlockDelegate(this));
    setFixedHeight(kBlockH + 4 + horizontalScrollBar()->sizeHint().height());
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setStyleSheet("QListWidget { background: rgb(20,20,20); border: none; }");
    pxPerSec_ = std::clamp(QSettings().value("shelf/pxPerSec", 30.0).toDouble(), kMinZoom, kMaxZoom);
    auto* th = Thumbnailer::instance();
    connect(th, &Thumbnailer::ready, this, [this](int lane, quint64 tag, const QString&, double, const QImage& img) {
        if (lane != Thumbnailer::Shelf) return;
        const auto it = pending_.constFind(tag);
        if (it == pending_.constEnd()) return;
        const auto [key, ms] = *it;
        pending_.erase(it);
        pendingKeys_.remove(key + '@' + QString::number(ms));
        if (img.isNull()) return;
        QMap<qint64, QPixmap>& m = tiles_[key];
        m.insert(ms, QPixmap::fromImage(img));
        while (m.size() > 600) m.erase(m.begin());  // bounded: the oldest times go first
        if (!aspect_.contains(key)) aspect_.insert(key, double(img.width()) / std::max(1, img.height()));
        ++thumbs_;
        viewport()->update();
    });
    connect(th, &Thumbnailer::durationKnown, this, [this](const QString& path, double seconds) {
        if (seconds <= 0 || SequenceScanner::isImageFile(path) || dur_.value(path) == seconds) return;
        dur_.insert(path, seconds);
        doItemsLayout();
    });
    // Scrolled or zoomed: the frames that were asked for may be off the shelf now.
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, [this] { dropRequests(); });
    connect(this, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) { emit play(row(it)); });
    // Keep the current row right after the user drags items around.
    connect(model(), &QAbstractItemModel::rowsMoved, this, [this] {
        for (int i = 0; i < count(); ++i)
            if (item(i)->data(CurrentRole).toBool()) current_ = i;
    });
}

void Playlist::dropRequests() {
    Thumbnailer::instance()->clear(Thumbnailer::Shelf);
    pending_.clear();
    pendingKeys_.clear();
}

// The source length of a piece's file (movies: from the thumbnailer; sequences: frames / rate).
double Playlist::sourceLength(const Segment& g) const {
    if (SequenceScanner::isImageFile(g.path)) {
        auto it = seqs_.constFind(g.path);
        if (it == seqs_.constEnd()) it = seqs_.insert(g.path, SequenceScanner::scan(g.path));
        return it->count() / (g.fps > 0 ? g.fps : 24.0);
    }
    return dur_.value(g.path, -1);
}

double Playlist::pieceLength(const Segment& g) const {
    const double a = std::max(0.0, g.in);
    double b = g.out;
    if (b < 0) {
        const double d = sourceLength(g);
        b = d > 0 ? d : a + kUnknownLength;
    }
    return std::max(0.0, b - a);
}

int Playlist::blockWidth(int row) const {
    double w = 0;
    for (const Segment& g : segmentsAt(row)) w += pieceLength(g) * pxPerSec_;
    return std::max(kMinBlockW, int(std::lround(w)));
}

void Playlist::setPlayhead(int seg, double seconds) {
    if (seg == playSeg_ && std::abs(seconds - playhead_) < 1e-4 && playRow_ == current_) return;
    const int oldX = playheadX();
    playSeg_ = seg;
    playhead_ = seconds;
    playRow_ = current_;
    const int x = playheadX();
    const int h = viewport()->height();
    if (oldX >= -10) viewport()->update(QRect(oldX - 8, 0, 16, h));
    if (x >= -10) viewport()->update(QRect(x - 8, 0, 16, h));
    // Keep the playhead on the shelf while it moves (not while the user scrolls or scrubs).
    if (current_ >= 0 && !scrubbing_ && sinceUserScroll_.isValid() && sinceUserScroll_.elapsed() < 3000) return;
    if (current_ >= 0 && !scrubbing_) {
        const int w = viewport()->width();
        if (x < 0 || x > w - 4) {
            const QRect r = visualItemRect(item(current_));
            const int content = horizontalScrollBar()->value() + (x < 0 && x >= -10 ? r.left() : x);
            horizontalScrollBar()->setValue(std::max(0, content - w / 10));
        }
    }
}

// Where the piece `seg` of block `row` shows time t, in viewport x (as paintBlock lays it out).
int Playlist::xFor(int row, int seg, double t) const {
    if (row < 0 || row >= count()) return -100;
    const Segments segs = segmentsAt(row);
    const QRect r = visualItemRect(item(row));
    double x0 = r.left();
    for (int k = 0; k < segs.size(); ++k) {
        const double a = std::max(0.0, segs[k].in), len = pieceLength(segs[k]);
        const double w = std::max<double>(len * pxPerSec_, segs.size() == 1 ? r.width() : 1);
        if (k == seg) return int(std::lround(x0 + std::clamp(t - a, 0.0, len) * pxPerSec_));
        x0 += w;
    }
    return -100;
}

int Playlist::playheadX() const {
    if (current_ < 0 || playhead_ < 0 || playRow_ != current_) return -100;
    return xFor(current_, playSeg_, playhead_);
}

// The piece and the time at viewport x.
bool Playlist::locate(int vx, int* row, int* seg, double* t) const {
    for (int r = 0; r < count(); ++r) {
        const QRect rr = visualItemRect(item(r));
        if (vx < rr.left() || vx > rr.right()) continue;
        const Segments segs = segmentsAt(r);
        double x0 = rr.left();
        for (int k = 0; k < segs.size(); ++k) {
            const double a = std::max(0.0, segs[k].in), len = pieceLength(segs[k]);
            const double w = std::max<double>(len * pxPerSec_, segs.size() == 1 ? rr.width() : 1);
            if (vx <= x0 + w || k == segs.size() - 1) {
                *row = r;
                *seg = k;
                const double frame = 1.0 / (segs[k].fps > 0 ? segs[k].fps : 24.0);
                *t = std::clamp(a + (vx - x0) * len / std::max(1.0, w), a, std::max(a, a + len - frame));
                return true;
            }
            x0 += w;
        }
    }
    return false;
}

// The playhead over every block: a line through the whole shelf, a handle on top to drag.
void Playlist::paintEvent(QPaintEvent* e) {
    QListWidget::paintEvent(e);
    const int x = playheadX();
    if (x < -8 || x > viewport()->width() + 8) return;
    QPainter p(viewport());
    p.setRenderHint(QPainter::Antialiasing);
    const QColor c(255, 70, 50);
    p.fillRect(QRect(x - 1, 0, 2, viewport()->height()), c);
    QPolygonF handle;
    handle << QPointF(x - 6, 0) << QPointF(x + 6, 0) << QPointF(x + 6, 6) << QPointF(x, 12) << QPointF(x - 6, 6);
    p.setPen(Qt::NoPen);
    p.setBrush(c);
    p.drawPolygon(handle);
}

// A click on a filmstrip puts the playhead there (the viewer goes to that frame); the
// handle drags (scrubs). Dragging a block itself still moves it along the shelf.
void Playlist::mousePressEvent(QMouseEvent* e) {
    pressPos_ = e->position().toPoint();
    const int x = playheadX();
    if (e->button() == Qt::LeftButton && e->modifiers() == Qt::NoModifier && x >= -8 && std::abs(pressPos_.x() - x) <= 7) {
        scrubbing_ = true;
        e->accept();
        return;
    }
    QListWidget::mousePressEvent(e);
}

void Playlist::mouseMoveEvent(QMouseEvent* e) {
    if (scrubbing_) {
        int row, seg;
        double t;
        if (locate(int(e->position().x()), &row, &seg, &t)) emit seekRequested(row, seg, t);
        e->accept();
        return;
    }
    QListWidget::mouseMoveEvent(e);
}

void Playlist::mouseReleaseEvent(QMouseEvent* e) {
    const bool wasScrub = scrubbing_;
    scrubbing_ = false;
    if (wasScrub) {
        e->accept();
        return;
    }
    QListWidget::mouseReleaseEvent(e);
    const QPoint d = e->position().toPoint() - pressPos_;
    if (e->button() == Qt::LeftButton && e->modifiers() == Qt::NoModifier &&
        d.manhattanLength() < QApplication::startDragDistance()) {
        int row, seg;
        double t;
        if (locate(int(e->position().x()), &row, &seg, &t)) emit seekRequested(row, seg, t);
    }
}

// One filmstrip: each piece's frames tiled along its length; a thin gap between the pieces
// of a merged block; the name over the top; the playhead in the playing block.
void Playlist::paintBlock(QPainter* p, const QRect& rect, int row, bool selected) const {
    p->save();
    const Segments segs = segmentsAt(row);
    const QRect r = rect.adjusted(0, 2, 0, -2);
    p->fillRect(r, QColor(8, 8, 8));
    const QRect strip(r.left(), r.top() + (r.height() - kStripH) / 2, r.width(), kStripH);
    const QRect visible = viewport()->rect();
    const int thumbH = int(std::lround(kStripH * devicePixelRatioF()));
    double x0 = strip.left();
    for (int k = 0; k < segs.size(); ++k) {
        const Segment& g = segs[k];
        const double a = std::max(0.0, g.in), len = pieceLength(g);
        const double w = std::max<double>(len * pxPerSec_, segs.size() == 1 ? strip.width() : 1);
        const QRectF piece(x0, strip.top(), w, strip.height());
        p->setClipRect(piece.toAlignedRect().intersected(visible));
        const double tileW = std::max(16.0, kStripH * aspect_.value(g.path, 16.0 / 9.0));
        const double frame = 1.0 / std::max(1.0, g.fps > 0 ? g.fps : 24.0);
        const QMap<qint64, QPixmap> have = tiles_.value(g.path);
        for (double x = piece.left(); x < piece.right(); x += tileW) {
            const QRectF tile(x, piece.top(), tileW, piece.height());
            if (tile.right() < visible.left() || tile.left() > visible.right()) continue;
            const double t = std::clamp(a + (x - piece.left() + tileW / 2) / pxPerSec_, a, std::max(a, a + len - frame));
            const qint64 ms = qint64(std::llround(t * 1000));
            // the frame for this place, else the nearest one there is (while it comes)
            auto it = have.constFind(ms);
            bool exact = it != have.constEnd();
            if (!exact && !have.isEmpty()) {
                auto hi = have.lowerBound(ms);
                if (hi == have.constEnd()) --hi;
                else if (hi != have.constBegin()) {
                    auto lo = std::prev(hi);
                    if (ms - lo.key() < hi.key() - ms) hi = lo;
                }
                it = hi;
            }
            if (it != have.constEnd()) p->drawPixmap(tile, it.value(), QRectF(it.value().rect()));
            if (!exact) const_cast<Playlist*>(this)->requestTile(g, t, ms, thumbH);
        }
        p->setClipping(false);
        if (k > 0) p->fillRect(QRectF(x0 - 1, strip.top(), 2, strip.height()), QColor(8, 8, 8));
        x0 += w;
    }
    // name (and the piece's range, or how many pieces) over the top of the strip
    if (!segs.isEmpty() && r.width() > 30) {
        QString text = labelFor(segs[0].path);
        if (segs.size() > 1) text += "  " + QCoreApplication::translate("Playlist", "(%n pieces)", nullptr, int(segs.size()));
        else if (!segs[0].whole())
            text += QString("  %1-%2").arg(clock(std::max(0.0, segs[0].in)),
                                           segs[0].out >= 0 ? clock(segs[0].out) : QCoreApplication::translate("Playlist", "end"));
        QFont f = font();
        f.setPointSizeF(std::max(6.5, f.pointSizeF() - 1));
        f.setBold(row == current_);
        p->setFont(f);
        const QFontMetrics fm(f);
        const QString shown = fm.elidedText(text, Qt::ElideMiddle, r.width() - 8);
        const QRect band(r.left() + 2, strip.top() + 2, std::min(r.width() - 4, fm.horizontalAdvance(shown) + 8), fm.height() + 2);
        p->fillRect(band, QColor(0, 0, 0, 170));
        p->setPen(QColor(240, 240, 240));
        p->drawText(band.adjusted(4, 0, -2, 0), Qt::AlignVCenter | Qt::AlignLeft, shown);
    }
    // selected: a yellow frame (as in QuickTime); playing: a white one
    if (selected || row == current_) {
        p->setPen(QPen(selected ? QColor(255, 204, 0) : QColor(235, 235, 235), selected ? 3 : 2));
        p->setBrush(Qt::NoBrush);
        p->drawRoundedRect(QRectF(r).adjusted(1.5, 1.5, -1.5, -1.5), 3, 3);
    }
    p->restore();
}

// Asks for the frame of piece g at time t (once; drawn when it comes).
void Playlist::requestTile(const Segment& g, double t, qint64 ms, int height) {
    if (Link::isRemote(g.path)) return;
    const QString pk = g.path + '@' + QString::number(ms);
    if (pendingKeys_.contains(pk)) return;
    QString file = g.path;
    double at = t;
    if (SequenceScanner::isImageFile(g.path)) {  // a sequence: the file of that frame
        auto it = seqs_.constFind(g.path);
        if (it == seqs_.constEnd()) it = seqs_.insert(g.path, SequenceScanner::scan(g.path));
        const Sequence& q = *it;
        if (q.count() <= 0) return;
        int f = std::clamp(q.first + int(std::floor(t * (g.fps > 0 ? g.fps : 24.0) + 1e-6)), q.first, q.last);
        while (f > q.first && !q.present[size_t(f - q.first)]) --f;  // a missing frame: the one before
        if (!q.present[size_t(f - q.first)]) return;
        file = q.pathFor(f);
        at = 0;
    }
    const quint64 tag = nextTag_++;
    pending_.insert(tag, {g.path, ms});
    pendingKeys_.insert(pk);
    Thumbnailer::instance()->request(Thumbnailer::Shelf, file, at, height, tag);
}

// Alt+wheel: the shelf's zoom (how long each clip is shown), the time under the mouse
// staying under it. The height never changes.
void Playlist::zoomBy(double factor, int anchorX) {
    const double old = pxPerSec_;
    const double next = std::clamp(old * factor, kMinZoom, kMaxZoom);
    if (next == old) return;
    QScrollBar* sb = horizontalScrollBar();
    const double content = sb->value() + anchorX;
    pxPerSec_ = next;
    QSettings().setValue("shelf/pxPerSec", pxPerSec_);
    dropRequests();
    doItemsLayout();
    sb->setValue(int(std::lround(content * next / old - anchorX)));
    viewport()->update();
}

// The wheel over the shelf scrolls it sideways; with Alt it zooms.
void Playlist::wheelEvent(QWheelEvent* e) {
    // Alt turns a wheel into a sideways wheel on some systems: take whichever moved.
    const QPoint ad = e->angleDelta();
    const int d = std::abs(ad.y()) >= std::abs(ad.x()) ? ad.y() : ad.x();
    if (e->modifiers() & Qt::AltModifier) {
        zoomBy(std::pow(1.0018, d), int(e->position().x()));
    } else {
        QScrollBar* sb = horizontalScrollBar();
        sb->setValue(sb->value() - d);
        sinceUserScroll_.start();
    }
    e->accept();
}

bool Playlist::isMediaFile(const QString& path) {
    const QString ext = QFileInfo(path).suffix().toLower();
    return kMovieExt.contains(ext) || SequenceScanner::isImageFile(path);
}

QStringList Playlist::expand(const QStringList& paths) {
    QStringList out;
    for (const QString& p : paths) {
        if (Link::isRemote(p)) {  // a web address (from a coreplay:// link): not a file path
            out << p;
            continue;
        }
        const QFileInfo fi(p);
        if (!fi.isDir()) {
            out << fi.absoluteFilePath();
            continue;
        }
        QStringList movies;
        for (const QString& n : QDir(p).entryList(QDir::Files, QDir::Name))
            if (kMovieExt.contains(QFileInfo(n).suffix().toLower())) movies << QDir(p).absoluteFilePath(n);
        out << movies << SequenceScanner::sequencesInFolder(p);
        // Sequences are often one folder per shot: look one level down too.
        for (const QString& sub : QDir(p).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            out << SequenceScanner::sequencesInFolder(QDir(p).absoluteFilePath(sub));
    }
    return out;
}

QString Playlist::segmentLabel(const Segment& s) { return labelFor(s.path); }

QListWidgetItem* Playlist::makeItem(const Segments& s) {
    auto* it = new QListWidgetItem;
    it->setData(IdRole, nextId_++);
    it->setData(SegRole, segmentsToVariant(s));
    it->setData(PathRole, s.isEmpty() ? QString() : s[0].path);
    relabel(it);
    return it;
}

void Playlist::relabel(QListWidgetItem* it) {
    const Segments s = segmentsFromVariant(it->data(SegRole));
    if (s.isEmpty()) return;
    it->setText(labelFor(s[0].path));
    QStringList tip;
    for (const Segment& g : s) {
        QString t = QDir::toNativeSeparators(g.path);
        if (!g.whole()) t += QString("  [%1 - %2]").arg(clock(std::max(0.0, g.in)), g.out >= 0 ? clock(g.out) : tr("end"));
        tip << t;
    }
    it->setToolTip(tip.join('\n'));
}

void Playlist::addPaths(const QStringList& paths) {
    for (const QString& p : expand(paths)) addItem(makeItem({Segment{p}}));
}

QString Playlist::pathAt(int r) const {
    if (r < 0 || r >= count()) return {};
    return item(r)->data(PathRole).toString();
}

Segments Playlist::segmentsAt(int r) const {
    if (r < 0 || r >= count()) return {};
    return segmentsFromVariant(item(r)->data(SegRole));
}

void Playlist::setSegments(int r, const Segments& s) {
    if (r < 0 || r >= count() || s.isEmpty()) return;
    QListWidgetItem* it = item(r);
    it->setData(SegRole, segmentsToVariant(s));
    it->setData(PathRole, s[0].path);
    relabel(it);
    doItemsLayout();
}

void Playlist::insertBlock(int r, const Segments& s) {
    if (s.isEmpty()) return;
    r = std::clamp(r, 0, count());
    insertItem(r, makeItem(s));
    if (current_ >= r) ++current_;
    restyle();
}

QList<int> Playlist::selectedRows() const {
    QList<int> rows;
    for (QListWidgetItem* it : selectedItems()) rows << row(it);
    std::sort(rows.begin(), rows.end());
    return rows;
}

double Playlist::knownLength(int r) const {
    double len = 0;
    for (const Segment& g : segmentsAt(r)) {
        if (g.out < 0) return -1;
        len += g.out - std::max(0.0, g.in);
    }
    return len;
}

bool Playlist::cut(int r, int seg, double t, double minLength) {
    Segments s = segmentsAt(r);
    if (seg < 0 || seg >= s.size()) return false;
    const Segment g = s[seg];
    const double a = std::max(0.0, g.in);
    const double edge = std::max(1e-3, minLength);
    if (t < a + edge || (g.out >= 0 && t > g.out - edge)) return false;
    Segment left = g, right = g;
    left.in = g.in;
    left.out = t;
    right.in = t;
    Segments first = s.mid(0, seg);
    first << left;
    Segments second{right};
    second += s.mid(seg + 1);
    const bool wasCurrent = r == current_;
    setSegments(r, first);
    insertItem(r + 1, makeItem(second));
    if (current_ > r) ++current_;
    if (wasCurrent) current_ = r;
    restyle();
    emit edited();
    return true;
}

int Playlist::merge(const QList<int>& rowsIn) {
    QList<int> rows = rowsIn;
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    if (rows.size() < 2) return -1;
    Segments all;
    for (int r : rows) all += segmentsAt(r);
    // Pieces of one clip that meet (a cut, merged back) become one piece again.
    Segments joined;
    for (const Segment& g : all) {
        if (!joined.isEmpty()) {
            Segment& last = joined.last();
            if (last.path == g.path && last.out >= 0 && g.in >= 0 && std::abs(last.out - g.in) < 1e-3) {
                last.out = g.out;
                continue;
            }
        }
        joined << g;
    }
    for (Segment& g : joined)  // a piece that is the whole clip again
        if (g.in >= 0 && g.in <= 1e-3 && g.out < 0) g.in = -1;
    const bool hadCurrent = rows.contains(current_);
    const int first = rows.first();
    for (int i = int(rows.size()) - 1; i >= 1; --i) {
        const int r = rows[i];
        if (r < current_) --current_;
        delete takeItem(r);
    }
    setSegments(first, joined);
    if (hadCurrent) current_ = first;
    restyle();
    clearSelection();
    item(first)->setSelected(true);
    emit edited();
    return first;
}

void Playlist::removeRows(QList<int> rows) {
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    for (int r : rows) {
        if (r < 0 || r >= count()) continue;
        if (r == current_) current_ = -1;
        else if (r < current_) --current_;
        delete takeItem(r);
    }
    restyle();
    emit edited();
}

void Playlist::moveRows(QList<int> rows, int to) {
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    if (rows.isEmpty()) return;
    to = std::clamp(to, 0, count());
    QList<QListWidgetItem*> moving;
    for (int i = int(rows.size()) - 1; i >= 0; --i) {
        if (rows[i] < 0 || rows[i] >= count()) continue;
        if (rows[i] < to) --to;
        moving.prepend(takeItem(rows[i]));
    }
    for (int i = 0; i < moving.size(); ++i) insertItem(to + i, moving[i]);
    current_ = -1;
    for (int i = 0; i < count(); ++i)
        if (item(i)->data(CurrentRole).toBool()) current_ = i;
    clearSelection();
    for (auto* it : moving) it->setSelected(true);
    emit edited();
}

void Playlist::setCurrent(int r) {
    current_ = r;
    restyle();
    if (r >= 0 && r < count()) scrollToItem(item(r));
}

void Playlist::restyle() {
    for (int i = 0; i < count(); ++i) {
        QFont f = item(i)->font();
        f.setBold(i == current_);
        item(i)->setFont(f);
        item(i)->setData(CurrentRole, i == current_);
    }
}

bool Playlist::save(const QString& file) const {
    QFile f(file);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream ts(&f);
    ts.setEncoding(QStringConverter::Utf8);
    ts << "#EXTM3U\n";
    // A piece's range as VLC writes it (#EXTVLCOPT start-time / stop-time); the pieces of
    // a merged block after the first carry #COREPLAY-JOIN.
    for (int i = 0; i < count(); ++i) {
        const Segments segs = segmentsAt(i);
        for (int k = 0; k < segs.size(); ++k) {
            const Segment& g = segs[k];
            if (k > 0) ts << "#COREPLAY-JOIN\n";
            ts << "#EXTINF:-1," << labelFor(g.path) << "\n";
            if (g.in >= 0) ts << "#EXTVLCOPT:start-time=" << QString::number(g.in, 'f', 6) << "\n";
            if (g.out >= 0) ts << "#EXTVLCOPT:stop-time=" << QString::number(g.out, 'f', 6) << "\n";
            if (g.fps > 0) ts << "#COREPLAY-FPS:" << QString::number(g.fps, 'g', 17) << "\n";
            ts << QDir::toNativeSeparators(g.path) << "\n";
        }
    }
    return true;
}

bool Playlist::load(const QString& file) {
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    QTextStream ts(&f);
    ts.setEncoding(QStringConverter::Utf8);
    const QDir base = QFileInfo(file).absoluteDir();
    QList<Segments> blocks;
    Segment next;
    bool join = false;
    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line.startsWith("#EXTVLCOPT:start-time=")) next.in = line.section('=', 1).toDouble();
        else if (line.startsWith("#EXTVLCOPT:stop-time=")) next.out = line.section('=', 1).toDouble();
        else if (line.startsWith("#COREPLAY-FPS:")) next.fps = line.section(':', 1).toDouble();
        else if (line == "#COREPLAY-JOIN") join = true;
        if (line.isEmpty() || line.startsWith('#')) continue;
        const QString p = Link::isRemote(line) || QFileInfo(line).isAbsolute() ? line : base.absoluteFilePath(line);
        QStringList entries = next.whole() ? expand({p}) : QStringList{Link::isRemote(p) ? p : QFileInfo(p).absoluteFilePath()};
        for (const QString& e : entries) {
            Segment g = next;
            g.path = e;
            if (join && !blocks.isEmpty()) blocks.last() << g;
            else blocks << Segments{g};
            join = false;
        }
        next = Segment{};
        join = false;
    }
    clear();
    current_ = -1;
    for (const Segments& b : blocks) addItem(makeItem(b));
    return true;
}

void Playlist::sortByName() {
    QString cur = pathAt(current_);
    sortItems();
    current_ = -1;
    for (int i = 0; i < count(); ++i)
        if (pathAt(i) == cur) current_ = i;
    restyle();
}

void Playlist::shuffle() {
    QList<QListWidgetItem*> items;
    while (count()) items << takeItem(0);
    std::shuffle(items.begin(), items.end(), *QRandomGenerator::global());
    for (auto* it : items) addItem(it);
    current_ = -1;
    for (int i = 0; i < count(); ++i)
        if (item(i)->data(CurrentRole).toBool()) current_ = i;
}

void Playlist::dragEnterEvent(QDragEnterEvent* e) {
    if (e->source() != this && e->mimeData()->hasUrls()) e->acceptProposedAction();
    else QListWidget::dragEnterEvent(e);
}

void Playlist::dragMoveEvent(QDragMoveEvent* e) {
    if (e->source() != this && e->mimeData()->hasUrls()) e->acceptProposedAction();
    else QListWidget::dragMoveEvent(e);
}

// A drag from the playlist also carries the files (for the A / B compare slots).
QMimeData* Playlist::mimeData(const QList<QListWidgetItem*>& items) const {
    QMimeData* m = QListWidget::mimeData(items);
    QList<QUrl> urls;
    for (QListWidgetItem* it : items) urls << QUrl::fromLocalFile(pathAt(row(it)));
    if (m) m->setUrls(urls);
    return m;
}

void Playlist::dropEvent(QDropEvent* e) {
    if (e->source() == this) {  // blocks moved along the shelf
        // Move the dragged blocks to the drop place, in their order.
        QModelIndex at = indexAt(e->position().toPoint());
        int to = at.isValid() ? at.row() : count();
        if (at.isValid() && e->position().x() > visualRect(at).center().x()) ++to;
        moveRows(selectedRows(), to);
        e->setDropAction(Qt::CopyAction);  // the list must not delete the moved items again
        e->accept();
        return;
    }
    if (!e->mimeData()->hasUrls()) return;
    QStringList paths;
    for (const QUrl& u : e->mimeData()->urls())
        if (u.isLocalFile()) paths << u.toLocalFile();
    e->acceptProposedAction();
    emit dropped(paths, true);  // a drop on the playlist always appends
}

// While the playlist has focus, its own keys (Delete, Enter, arrows, Home/End,
// Page Up/Down) act on the list, not on the player's hotkeys.
bool Playlist::event(QEvent* e) {
    if (e->type() == QEvent::ShortcutOverride) {
        auto* k = static_cast<QKeyEvent*>(e);
        if (k->modifiers() == Qt::NoModifier || k->modifiers() == Qt::ShiftModifier) {
            switch (k->key()) {
                case Qt::Key_Delete: case Qt::Key_Return: case Qt::Key_Enter:
                case Qt::Key_Home: case Qt::Key_End:
                case Qt::Key_PageUp: case Qt::Key_PageDown:
                    e->accept();
                    return true;
                case Qt::Key_Left: case Qt::Key_Right: case Qt::Key_Up: case Qt::Key_Down:
                    // frame step and volume, as everywhere in the window
                    e->ignore();
                    return true;
                default: break;
            }
        }
    }
    return QListWidget::event(e);
}

void Playlist::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Delete) {
        removeRows(selectedRows());
        return;
    }
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        if (currentItem()) emit play(row(currentItem()));
        return;
    }
    QListWidget::keyPressEvent(e);
}

void Playlist::contextMenuEvent(QContextMenuEvent* e) {
    QMenu m(this);
    QListWidgetItem* it = itemAt(e->pos());
    if (it) m.addAction(tr("&Play"), this, [this, it] { emit play(row(it)); });
    if (it && current_ >= 0 && row(it) != current_)
        m.addAction(tr("&Compare with Playing Clip (A/B)"), this, [this, it] { emit compare(row(it)); });
    m.addAction(tr("&Add Files..."), this, [this] {
        const QStringList f = QFileDialog::getOpenFileNames(this, tr("Add Files"));
        if (!f.isEmpty()) addPaths(f);
    });
    m.addAction(tr("Add &Folder..."), this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Add Folder"));
        if (!d.isEmpty()) addPaths({d});
    });
    m.addSeparator();
    m.addAction(tr("&Merge"), this, [this] { merge(selectedRows()); })->setEnabled(selectedRows().size() > 1);
    m.addAction(tr("&Remove"), this, [this] { removeRows(selectedRows()); })->setEnabled(!selectedItems().isEmpty());
    m.addAction(tr("&Clear"), this, [this] {
        clear();
        current_ = -1;
        emit edited();
    });
    m.addSeparator();
    m.addAction(tr("&Sort by Name"), this, &Playlist::sortByName);
    m.addAction(tr("Shu&ffle"), this, &Playlist::shuffle);
    m.addSeparator();
    m.addAction(tr("&Open Playlist..."), this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Open Playlist"), {}, tr("Playlists") + " (*.m3u8 *.m3u)");
        if (!f.isEmpty()) load(f);
    });
    m.addAction(tr("Sa&ve Playlist..."), this, [this] {
        const QString f = QFileDialog::getSaveFileName(this, tr("Save Playlist"), "playlist.m3u8", tr("Playlist") + " (*.m3u8)");
        if (!f.isEmpty()) save(f);
    });
    m.exec(e->globalPos());
}
