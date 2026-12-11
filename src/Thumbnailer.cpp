#include "Thumbnailer.h"

#include <mpv/client.h>
#include <mpv/render.h>

#include <QCoreApplication>
#include <QDir>
#include <chrono>
#include <cmath>
#include <vector>

Thumbnailer* Thumbnailer::instance(Lane lane) {
    static Thumbnailer* t[2] = {};
    Thumbnailer*& n = t[lane == Hover ? 1 : 0];
    if (!n) {
        n = new Thumbnailer;
        QObject::connect(qApp, &QCoreApplication::aboutToQuit, n, &Thumbnailer::shutdown);
    }
    return n;
}

Thumbnailer::Thumbnailer() { thread_ = std::thread([this] { run(); }); }

Thumbnailer::~Thumbnailer() { shutdown(); }

void Thumbnailer::shutdown() {
    {
        std::lock_guard<std::mutex> l(mu_);
        if (stop_) return;
        stop_ = true;
    }
    cv_.notify_all();
    frameCv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void Thumbnailer::request(Lane lane, const QString& path, double seconds, int height, quint64 tag) {
    if (path.isEmpty()) return;
    {
        std::lock_guard<std::mutex> l(mu_);
        Req r{lane, path, seconds, height, tag};
        if (lane == Hover) hover_ = r;
        else shelf_.push_back(r);
    }
    cv_.notify_one();
}

void Thumbnailer::clear(Lane lane) {
    std::lock_guard<std::mutex> l(mu_);
    if (lane == Hover) hover_.reset();
    else shelf_.clear();
}

void Thumbnailer::run() {
    for (;;) {
        Req r;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait(l, [this] { return stop_ || hover_ || !shelf_.empty(); });
            if (stop_) break;
            if (hover_) {
                r = *hover_;
                hover_.reset();
            } else {
                r = shelf_.front();
                shelf_.pop_front();
            }
        }
        const QImage img = grab(r);
        emit ready(int(r.lane), r.tag, r.path, r.t, img);
    }
    destroyMpv();
}

bool Thumbnailer::ensureMpv() {
    if (mpv_) return true;
    mpv_ = mpv_create();
    if (!mpv_) return false;
    auto opt = [this](const char* k, const char* v) { mpv_set_option_string(mpv_, k, v); };
    opt("config", "no");
    opt("terminal", "no");
    opt("load-scripts", "no");
    opt("ytdl", "no");
    opt("osc", "no");
    opt("vo", "libmpv");
    opt("hwdec", "no");
    opt("aid", "no");
    opt("sid", "no");
    opt("sub-auto", "no");
    opt("audio-file-auto", "no");
    opt("pause", "yes");
    opt("idle", "yes");
    opt("keep-open", "always");
    opt("image-display-duration", "inf");
    opt("vd-lavc-threads", "2");
    opt("demuxer-max-bytes", "8MiB");
    opt("cache", "no");
    opt("msg-level", "all=no");
    if (mpv_initialize(mpv_) < 0) {
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
        return false;
    }
    mpv_render_param params[] = {{MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_SW)},
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (mpv_render_context_create(&rc_, mpv_, params) < 0) {
        rc_ = nullptr;
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
        return false;
    }
    mpv_render_context_set_update_callback(rc_, [](void* ctx) {
        auto* self = static_cast<Thumbnailer*>(ctx);
        {
            std::lock_guard<std::mutex> l(self->frameMu_);
            self->frameFlag_ = true;
        }
        self->frameCv_.notify_all();
    }, this);
    return true;
}

void Thumbnailer::destroyMpv() {
    if (rc_) {
        mpv_render_context_free(rc_);
        rc_ = nullptr;
    }
    if (mpv_) {
        mpv_terminate_destroy(mpv_);
        mpv_ = nullptr;
    }
    loaded_.clear();
}

// Waits for an mpv event (FILE_LOADED, PLAYBACK_RESTART...). END_FILE ends the wait too.
bool Thumbnailer::waitFor(int eventId, int ms, int* error) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
        {
            std::lock_guard<std::mutex> l(mu_);
            if (stop_) return false;
        }
        mpv_event* e = mpv_wait_event(mpv_, 0.05);
        if (e->event_id == eventId) return true;
        if (e->event_id == MPV_EVENT_END_FILE && eventId != MPV_EVENT_END_FILE) {
            auto* ef = static_cast<mpv_event_end_file*>(e->data);
            if (ef->reason == MPV_END_FILE_REASON_ERROR) {
                if (error) *error = ef->error;
                return false;
            }
        }
    }
    return false;
}

QImage Thumbnailer::grab(const Req& r) {
    if (r.path == failed_) return {};
    if (!ensureMpv()) return {};
    if (r.path != loaded_) {
        loaded_.clear();
        const QByteArray p = QDir::toNativeSeparators(r.path).toUtf8();
        const char* cmd[] = {"loadfile", p.constData(), "replace", nullptr};
        mpv_command(mpv_, cmd);
        if (!waitFor(MPV_EVENT_FILE_LOADED, 8000)) {
            failed_ = r.path;
            return {};
        }
        loaded_ = r.path;
        double dur = 0;
        if (mpv_get_property(mpv_, "duration", MPV_FORMAT_DOUBLE, &dur) >= 0 && dur > 0) emit durationKnown(r.path, dur);
        int64_t w = 0, h = 0;
        // dwidth / dheight: the picture as shown (pixel aspect applied); known once decoded,
        // so the first wait (below) gives it; width / height now as a first guess.
        mpv_get_property(mpv_, "width", MPV_FORMAT_INT64, &w);
        mpv_get_property(mpv_, "height", MPV_FORMAT_INT64, &h);
        aspect_ = (w > 0 && h > 0) ? double(w) / double(h) : 16.0 / 9.0;
    }
    {
        std::lock_guard<std::mutex> l(frameMu_);
        frameFlag_ = false;
    }
    // Hover: a keyframe seek (fast on long movies); the shelf: the exact frame.
    const QByteArray t = QByteArray::number(std::max(0.0, r.t), 'f', 4);
    const char* seek[] = {"seek", t.constData(), r.lane == Hover ? "absolute+keyframes" : "absolute+exact", nullptr};
    mpv_command(mpv_, seek);
    const bool restarted = waitFor(MPV_EVENT_PLAYBACK_RESTART, 5000);
    // The new frame reaches the renderer: wait for its update, then draw it. A seek to the
    // frame already shown sends no update: once the seek is done, a short wait is enough.
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(restarted ? 250 : 3000);
    bool have = false;
    while (!have && std::chrono::steady_clock::now() < until) {
        std::unique_lock<std::mutex> l(frameMu_);
        frameCv_.wait_for(l, std::chrono::milliseconds(50), [this] { return frameFlag_; });
        frameFlag_ = false;
        l.unlock();
        if (mpv_render_context_update(rc_) & MPV_RENDER_UPDATE_FRAME) have = true;
        else {
            // events keep flowing (the core waits for us to read them)
            while (mpv_wait_event(mpv_, 0)->event_id != MPV_EVENT_NONE) {}
        }
    }
    int64_t dw = 0, dh = 0;
    if (mpv_get_property(mpv_, "dwidth", MPV_FORMAT_INT64, &dw) >= 0 &&
        mpv_get_property(mpv_, "dheight", MPV_FORMAT_INT64, &dh) >= 0 && dw > 0 && dh > 0)
        aspect_ = double(dw) / double(dh);
    const int h = std::clamp(r.height, 16, 1080);
    const int w = std::clamp(int(std::lround(h * aspect_)), 16, 4096);
    int size[2] = {w, h};
    size_t stride = (size_t(w) * 4 + 63) / 64 * 64;
    std::vector<unsigned char> buf(stride * size_t(h));
    mpv_render_param rp[] = {{MPV_RENDER_PARAM_SW_SIZE, size},
                             {MPV_RENDER_PARAM_SW_FORMAT, const_cast<char*>("rgb0")},
                             {MPV_RENDER_PARAM_SW_STRIDE, &stride},
                             {MPV_RENDER_PARAM_SW_POINTER, buf.data()},
                             {MPV_RENDER_PARAM_INVALID, nullptr}};
    if (mpv_render_context_render(rc_, rp) < 0) return {};
    // rgb0 leaves the 4th byte 0; some Qt paint paths read it as alpha (a see-through,
    // blown-out picture), so make every pixel opaque.
    for (int y = 0; y < h; ++y) {
        unsigned char* px = buf.data() + size_t(y) * stride;
        for (int x = 0; x < w; ++x) px[size_t(x) * 4 + 3] = 0xFF;
    }
    QImage img(buf.data(), w, h, int(stride), QImage::Format_RGBX8888);
    return img.copy();
}
