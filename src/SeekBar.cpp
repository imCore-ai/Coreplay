#include "SeekBar.h"

#include <QMouseEvent>
#include <QPainter>
#include <algorithm>
#include <cmath>

// The picture over the seek bar: the frame under the mouse and its time.
class HoverTip : public QWidget {
public:
    explicit HoverTip(SeekBar* bar, QWidget* parent) : QWidget(parent), bar_(bar) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        setObjectName("seekHoverTip");
    }
    static constexpr int kPicH = 108;
    QSize want() const {
        const QImage& im = bar_->hoverImg_;
        const int w = im.isNull() ? 192 : std::clamp(int(std::lround(kPicH * double(im.width()) / std::max(1, im.height()))), 60, 360);
        return {w + 4, kPicH + 4 + 18};
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.fillRect(rect(), QColor(16, 16, 16, 235));
        const QRect pic(2, 2, width() - 4, kPicH);
        p.fillRect(pic, Qt::black);
        if (!bar_->hoverImg_.isNull()) p.drawImage(pic, bar_->hoverImg_);
        p.setPen(QColor(235, 235, 235));
        p.drawText(QRect(0, pic.bottom() + 1, width(), 18), Qt::AlignCenter, bar_->hoverText_);
        p.setPen(QColor(90, 90, 90));
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }

private:
    SeekBar* bar_;
};

SeekBar::SeekBar(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::NoFocus);
    setMinimumHeight(16);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setCursor(Qt::PointingHandCursor);
    setMouseTracking(true);
}

void SeekBar::setCacheMask(std::vector<bool> cached, std::vector<bool> missing) {
    cached_ = std::move(cached);
    missing_ = std::move(missing);
    update();
}

double SeekBar::toSeconds(int x) const {
    const double t = std::clamp(double(x - 4) / std::max(1, width() - 8), 0.0, 1.0);
    return t * dur_;
}

int SeekBar::toX(double s) const {
    const int w = std::max(1, width() - 8);
    return 4 + int(std::clamp(s / std::max(1e-9, dur_), 0.0, 1.0) * w);
}

void SeekBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const QRect track = rect().adjusted(4, height() / 2 - 3, -4, -(height() / 2 - 3));
    p.fillRect(track, palette().color(QPalette::Mid));
    auto band = [&](const std::vector<bool>& mask, const QColor& c, int top, int h) {
        const int n = int(mask.size());
        if (!n) return;
        for (int i = 0; i < n;) {
            if (!mask[size_t(i)]) { ++i; continue; }
            int j = i;
            while (j < n && mask[size_t(j)]) ++j;
            const int x0 = track.left() + int(double(i) / n * track.width());
            const int x1 = track.left() + int(double(j) / n * track.width());
            p.fillRect(QRect(x0, top, std::max(1, x1 - x0), h), c);
            i = j;
        }
    };
    band(cached_, QColor(140, 140, 140), track.top(), track.height());
    band(missing_, QColor(225, 225, 225), track.bottom() - 1, 3);  // greys only: no accent colours
    if (dur_ > 0) {
        // A cut piece: the source outside it is dimmed.
        if (clipA_ >= 0 || clipB_ >= 0) {
            const int xa = toX(std::max(0.0, clipA_)), xb = toX(clipB_ >= 0 ? clipB_ : dur_);
            p.fillRect(QRect(0, 0, xa, height()), QColor(0, 0, 0, 150));
            p.fillRect(QRect(xb, 0, width() - xb, height()), QColor(0, 0, 0, 150));
        }
        if (a_ >= 0 || b_ >= 0) {
            const double a = a_ >= 0 ? a_ : 0, b = b_ >= 0 ? b_ : dur_;
            const int xa = track.left() + int(a / dur_ * track.width());
            const int xb = track.left() + int(b / dur_ * track.width());
            p.fillRect(QRect(xa, 1, std::max(1, xb - xa), 3), QColor(170, 170, 170));
        }
        // In / out (render selection): the range lit on the track, a bracket at each end.
        if (in_ >= 0 || out_ >= 0) {
            const int xi = toX(in_ >= 0 ? in_ : 0), xo = toX(out_ >= 0 ? out_ : dur_);
            p.fillRect(QRect(xi, track.top(), std::max(1, xo - xi), track.height()), QColor(255, 255, 255, 110));
            p.fillRect(QRect(xi, height() - 4, std::max(1, xo - xi), 2), QColor(240, 240, 240));
            const QColor c(250, 250, 250);
            if (in_ >= 0) {
                p.fillRect(QRect(xi, 0, 2, height()), c);
                p.fillRect(QRect(xi, 0, 5, 2), c);
                p.fillRect(QRect(xi, height() - 2, 5, 2), c);
            }
            if (out_ >= 0) {
                p.fillRect(QRect(xo - 2, 0, 2, height()), c);
                p.fillRect(QRect(xo - 5, 0, 5, 2), c);
                p.fillRect(QRect(xo - 5, height() - 2, 5, 2), c);
            }
        }
        // Chapter marks: a short light line through the track, shorter than the position handle.
        for (double c : chapters_) {
            if (c <= 0 || c >= dur_) continue;  // the first chapter starts at the start
            const int xc = track.left() + int(c / dur_ * track.width());
            p.fillRect(QRect(xc, track.top() - 3, 1, track.height() + 6), QColor(225, 225, 225));
        }
        const int x = track.left() + int(std::clamp(pos_ / dur_, 0.0, 1.0) * track.width());
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(220, 220, 220));
        p.drawRect(QRect(x - 2, 1, 4, height() - 2));
    }
}

void SeekBar::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton || dur_ <= 0) return;
    dragging_ = true;
    pos_ = toSeconds(int(e->position().x()));
    update();
    emit seekRequested(pos_);
}

void SeekBar::mouseMoveEvent(QMouseEvent* e) {
    if (dur_ > 0) emit hovered(toSeconds(int(e->position().x())));
    if (!dragging_) return;
    pos_ = toSeconds(int(e->position().x()));
    update();
    emit seekRequested(pos_);
}

void SeekBar::mouseReleaseEvent(QMouseEvent*) { dragging_ = false; }

void SeekBar::leaveEvent(QEvent*) {
    hideHover();
    emit hoverLeft();
}

void SeekBar::showHover(double seconds, const QString& text) {
    if (!tip_) tip_ = new HoverTip(this, window());
    hoverT_ = seconds;
    hoverText_ = text;
    placeTip();
    tip_->show();
    tip_->raise();
    tip_->update();
}

void SeekBar::setHoverImage(double seconds, const QImage& img) {
    if (!tip_ || !tip_->isVisible()) return;
    hoverImg_ = img;
    (void)seconds;
    placeTip();
    tip_->update();
}

void SeekBar::hideHover() {
    if (tip_) tip_->hide();
    hoverT_ = -1;
}

bool SeekBar::hoverVisible() const { return tip_ && tip_->isVisible(); }

// Centred over the time under the mouse, above the bar, inside the window.
void SeekBar::placeTip() {
    if (!tip_) return;
    const QSize s = static_cast<HoverTip*>(tip_)->want();
    tip_->resize(s);
    const QPoint at = mapTo(window(), QPoint(toX(hoverT_), 0));
    const int x = std::clamp(at.x() - s.width() / 2, 2, std::max(2, window()->width() - s.width() - 2));
    tip_->move(x, std::max(0, at.y() - s.height() - 6));
}
