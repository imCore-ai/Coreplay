#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QListWidget>
#include <QMap>
#include <QPixmap>
#include <QSet>
#include <QStringList>

#include "Clip.h"
#include "seq/Sequence.h"

// The playlist shelf: a row of filmstrips along the bottom of the window, as in QuickTime
// Player: each clip as wide as it is long, with frames from along it. The wheel scrolls
// it sideways; Alt+wheel zooms (the length shown, never the height). A block is one clip, a piece of one (cut with Ctrl+B), or several pieces
// merged into one (Ctrl+M). Drag blocks to change the order. Items are movie files or
// image sequences (stored as the path of the frame that was opened). Saves and loads .m3u8.
class Playlist : public QListWidget {
    Q_OBJECT
public:
    explicit Playlist(QWidget* parent = nullptr);

    static bool isMediaFile(const QString& path);
    // Expands folders into their media files and sequences (one entry per sequence).
    static QStringList expand(const QStringList& paths);

    void addPaths(const QStringList& paths);     // appends; folders are expanded
    QString pathAt(int row) const;               // the block's first clip
    Segments segmentsAt(int row) const;
    void setSegments(int row, const Segments& s);
    void insertBlock(int row, const Segments& s);
    int currentRow() const { return current_; }
    void setCurrent(int row);
    int count() const { return QListWidget::count(); }
    QList<int> selectedRows() const;             // in shelf order

    // Cuts block `row` at `seconds` of its segment `seg` (a time inside that piece): two
    // blocks, each at least minLength long (a frame). False when the time is on an edge.
    bool cut(int row, int seg, double seconds, double minLength = 0);
    // Merges these blocks (shelf order) into one at the place of the first; pieces of one
    // clip that meet join again. Returns the merged block's row (-1 = fewer than two).
    int merge(const QList<int>& rows);
    void removeRows(QList<int> rows);
    // Moves these blocks (in their order) to sit before row `to` (count() = the end).
    void moveRows(QList<int> rows, int to);
    // The block's length in seconds when every piece has its out point (cut pieces), else -1.
    double knownLength(int row) const;

    bool save(const QString& file) const;
    bool load(const QString& file);

    void sortByName();
    void shuffle();

    static QString segmentLabel(const Segment& s);

    // The filmstrips: width from the length at this zoom (pixels per second of clip).
    int blockWidth(int row) const;
    double pieceLength(const Segment& g) const;      // seconds (a guess until the file is known)
    double zoom() const { return pxPerSec_; }
    void zoomBy(double factor, int anchorX);
    void setPlayhead(int seg, double seconds);       // the viewer's playhead, in the playing block
    int playheadX() const;                           // its place on the shelf (viewport x; < -10 = none)
    int xFor(int row, int seg, double t) const;
    bool locate(int vx, int* row, int* seg, double* t) const;   // the piece and time at viewport x
    void paintBlock(class QPainter* p, const QRect& rect, int row, bool selected) const;

signals:
    void play(int row);
    void compare(int row);   // A/B compare this item (B) with the playing one (A)
    void dropped(const QStringList& paths, bool append);
    void edited();           // blocks cut, merged or removed
    void seekRequested(int row, int seg, double seconds);   // clicked / scrubbed on a filmstrip

protected:
    bool event(QEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dropEvent(QDropEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    QMimeData* mimeData(const QList<QListWidgetItem*>& items) const override;

private:
    void restyle();
    void relabel(QListWidgetItem* it);
    void requestTile(const Segment& g, double t, qint64 ms, int height);
    void dropRequests();
    double sourceLength(const Segment& g) const;
    static constexpr double kMinZoom = 0.5, kMaxZoom = 600;   // pixels per second
    double pxPerSec_ = 30;
    QHash<QString, double> dur_;                       // movie lengths, by path
    QHash<QString, double> aspect_;                    // picture shapes, by path
    QHash<QString, QMap<qint64, QPixmap>> tiles_;      // frames, by path and time (ms)
    QHash<quint64, QPair<QString, qint64>> pending_;   // asked for: tag -> (path, ms)
    QSet<QString> pendingKeys_;
    mutable QHash<QString, Sequence> seqs_;
    quint64 nextTag_ = 1;
    int playSeg_ = -1;
    int playRow_ = -1;
    double playhead_ = -1;
    bool scrubbing_ = false;
    QPoint pressPos_;
    QElapsedTimer sinceUserScroll_;
    QListWidgetItem* makeItem(const Segments& s);
    int current_ = -1;
    quint64 nextId_ = 1;
    int thumbs_ = 0;          // pictures received (the tests)

public:
    int thumbCount() const { return thumbs_; }
    bool hasThumb(int row) const { return row >= 0 && row < count() && !tiles_.value(pathAt(row)).isEmpty(); }
};
