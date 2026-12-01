#pragma once
// Small pictures of a clip at a time: for the filmstrips on the playlist shelf and for the
// picture over the seek bar while the mouse is on it. Worker threads with their own
// windowless libmpv (software renderer), so the player is never slowed or touched.
// Movies and image files (a sequence's frame) both open in it.
#include <QImage>
#include <QObject>
#include <QString>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

class Thumbnailer : public QObject {
    Q_OBJECT
public:
    // lane Shelf: every request is made, in order. lane Hover: only the newest one waits
    // (the mouse moved on), and it goes before the shelf's.
    enum Lane { Shelf = 0, Hover = 1 };
    // One worker per lane, each with its own libmpv: the seek bar's picture never waits
    // behind the shelf's (which opens one file after another).
    static Thumbnailer* instance(Lane lane = Shelf);
    ~Thumbnailer() override;
    void request(Lane lane, const QString& path, double seconds, int height, quint64 tag);
    void clear(Lane lane);
    void shutdown();

signals:
    void ready(int lane, quint64 tag, const QString& path, double seconds, const QImage& image);
    void durationKnown(const QString& path, double seconds);   // a movie's length, once opened

private:
    Thumbnailer();
    struct Req {
        Lane lane;
        QString path;
        double t;
        int height;
        quint64 tag;
    };
    void run();
    QImage grab(const Req& r);
    bool ensureMpv();
    void destroyMpv();
    bool waitFor(int eventId, int ms, int* error = nullptr);

    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Req> shelf_;
    std::optional<Req> hover_;
    bool stop_ = false;

    // worker thread only
    struct mpv_handle* mpv_ = nullptr;
    struct mpv_render_context* rc_ = nullptr;
    QString loaded_;
    QString failed_;
    double aspect_ = 16.0 / 9.0;
    std::mutex frameMu_;
    std::condition_variable frameCv_;
    bool frameFlag_ = false;
};
