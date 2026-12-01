#pragma once
#include <QImage>
#include <QWidget>
#include <vector>

// Seek bar. For image sequences it also shows which frames are in the RAM cache
// (green) and which are missing on disk (red), plus the A-B loop range. For a movie with
// chapters, a mark at the start of each chapter. The in / out points of the render
// selection (I / O) are brackets with the range between them lit; a cut piece of a clip
// shows its part of the source lit and the rest dimmed. With the mouse over the bar, a
// picture of the frame under it floats above the bar.
class SeekBar : public QWidget {
    Q_OBJECT
public:
    explicit SeekBar(QWidget* parent = nullptr);
    void setDuration(double s) { dur_ = s; update(); }
    void setPosition(double s) { if (!dragging_) { pos_ = s; update(); } }
    void setCacheMask(std::vector<bool> cached, std::vector<bool> missing);
    void setAb(double a, double b) { a_ = a; b_ = b; update(); }
    void setInOut(double in, double out) { in_ = in; out_ = out; update(); }
    void setClipRange(double a, double b) { clipA_ = a; clipB_ = b; update(); }   // -1 = none
    void setChapters(std::vector<double> starts) { chapters_ = std::move(starts); update(); }
    int chapterMarks() const { return int(chapters_.size()); }
    QSize sizeHint() const override { return {400, 18}; }

    // The floating picture: shown at once with its time text, the picture when it comes.
    void showHover(double seconds, const QString& text);
    void setHoverImage(double seconds, const QImage& img);
    void hideHover();
    bool hoverVisible() const;
    bool hoverHasImage() const { return !hoverImg_.isNull(); }
    double hoverSeconds() const { return hoverT_; }
    double secondsAtX(int x) const { return toSeconds(x); }

signals:
    void seekRequested(double seconds);
    void hovered(double seconds);   // the mouse is over the bar at this time
    void hoverLeft();

protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;

private:
    double toSeconds(int x) const;
    int toX(double s) const;
    void placeTip();
    double dur_ = 0, pos_ = 0, a_ = -1, b_ = -1;
    double in_ = -1, out_ = -1, clipA_ = -1, clipB_ = -1;
    bool dragging_ = false;
    std::vector<bool> cached_, missing_;
    std::vector<double> chapters_;  // chapter starts, seconds
    class QWidget* tip_ = nullptr;
    QImage hoverImg_;
    QString hoverText_;
    double hoverT_ = -1;
    friend class HoverTip;
};
