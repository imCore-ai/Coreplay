#include "Export.h"
#include "MovFix.h"

#include <mpv/client.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QApplication>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

// ------------------------------------------------------------------ presets

bool ExportPreset::sequence() const { return QByteArray(of) == "image2"; }
bool ExportPreset::audioOnly() const { return !*ovc; }
bool ExportPreset::yuv() const { return QByteArray(pixfmt).startsWith("yuv"); }

namespace ExportPresets {

QString framePattern(const QString& output) {
    const QString norm = QDir::fromNativeSeparators(output);
    const int slash = norm.lastIndexOf('/');
    const QString dir = norm.left(slash + 1), name = norm.mid(slash + 1);
    static const QRegularExpression field(R"(%0?\d*d)"), hashes("#+");
    auto escape = [](QString s) { return s.replace('%', "%%"); };
    QString out;
    const QRegularExpressionMatch m = field.match(name);
    if (m.hasMatch()) {
        out = escape(name.left(m.capturedStart())) + m.captured() + escape(name.mid(m.capturedEnd()));
    } else {
        // the LAST run of # is the frame number (an earlier one is part of the name)
        QRegularExpressionMatch last;
        for (auto it = hashes.globalMatch(name); it.hasNext();) last = it.next();
        if (last.hasMatch()) {
            out = escape(name.left(last.capturedStart())) + "%0" + QString::number(last.capturedLength()) + "d"  /* not arg(): Qt reads "%0" as a place marker */ +
                  escape(name.mid(last.capturedEnd()));
        } else {
            const int dot = name.lastIndexOf('.');
            out = dot > 0 ? escape(name.left(dot)) + ".%04d" + escape(name.mid(dot)) : escape(name) + ".%04d";
        }
    }
    return escape(dir) + out;
}
const std::vector<ExportPreset>& all() {
    // Encoders all ship inside libmpv-2.dll (checked by name in the DLL).
    static const std::vector<ExportPreset> p = {
        // id, group, label, ext, of, ovc, ovcopts, pixfmt, oac, oacopts
        {"h264", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "H.264 MP4 (x264, high quality)"), "mp4", "mp4", "libx264", "crf=16,preset=medium", "yuv420p", "aac", "b=320k"},
        {"h264_nvenc", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "H.264 MP4 (NVIDIA GPU, fast)"), "mp4", "mp4", "h264_nvenc", "preset=p6,rc=vbr,cq=18,b=0", "yuv420p", "aac", "b=320k"},
        {"h265", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "H.265 / HEVC MP4 (x265)"), "mp4", "mp4", "libx265", "crf=18,preset=medium,x265-params=log-level=error", "yuv420p10le", "aac", "b=320k"},
        {"h265_nvenc", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "H.265 / HEVC MP4 (NVIDIA GPU, fast)"), "mp4", "mp4", "hevc_nvenc", "preset=p6,rc=vbr,cq=20,b=0", "p010le", "aac", "b=320k"},
        {"av1", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "AV1 MP4 (SVT-AV1)"), "mp4", "mp4", "libsvtav1", "crf=28,preset=8", "yuv420p10le", "aac", "b=320k"},
        {"av1_nvenc", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "AV1 MP4 (NVIDIA RTX 40+ GPU)"), "mp4", "mp4", "av1_nvenc", "preset=p6,rc=vbr,cq=24,b=0", "p010le", "aac", "b=320k"},
        {"vp9", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "VP9 WebM"), "webm", "webm", "libvpx-vp9", "crf=30,b=0,row-mt=1", "yuv420p", "libopus", "b=192k"},
        {"prores422hq", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "ProRes 422 HQ MOV"), "mov", "mov", "prores_ks", "profile=3,vendor=apl0", "yuv422p10le", "pcm_s24le", ""},
        {"prores422", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "ProRes 422 MOV"), "mov", "mov", "prores_ks", "profile=2,vendor=apl0", "yuv422p10le", "pcm_s24le", ""},
        {"prores422lt", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "ProRes 422 LT MOV"), "mov", "mov", "prores_ks", "profile=1,vendor=apl0", "yuv422p10le", "pcm_s24le", ""},
        {"prores422proxy", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "ProRes 422 Proxy MOV"), "mov", "mov", "prores_ks", "profile=0,vendor=apl0", "yuv422p10le", "pcm_s24le", ""},
        {"prores4444", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "ProRes 4444 MOV"), "mov", "mov", "prores_ks", "profile=4,vendor=apl0", "yuva444p10le", "pcm_s24le", ""},
        {"dnxhr_hq", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "DNxHR HQ MOV (8-bit)"), "mov", "mov", "dnxhd", "profile=dnxhr_hq", "yuv422p", "pcm_s24le", ""},
        {"dnxhr_hqx", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "DNxHR HQX MOV (10-bit)"), "mov", "mov", "dnxhd", "profile=dnxhr_hqx", "yuv422p10le", "pcm_s24le", ""},
        {"dnxhr_444", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "DNxHR 444 MOV (10-bit)"), "mov", "mov", "dnxhd", "profile=dnxhr_444", "yuv444p10le", "pcm_s24le", ""},
        {"cineform", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "CineForm MOV"), "mov", "mov", "cfhd", "quality=film1", "yuv422p10le", "pcm_s24le", ""},
        {"ffv1", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "FFV1 MKV (lossless)"), "mkv", "matroska", "ffv1", "level=3,slices=16,slicecrc=1", "yuv444p10le", "flac", ""},
        {"utvideo", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "Ut Video AVI (lossless)"), "avi", "avi", "utvideo", "", "gbrp", "pcm_s16le", ""},
        {"qtrle", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "QuickTime Animation MOV (lossless RGB)"), "mov", "mov", "qtrle", "", "rgb24", "pcm_s16le", ""},
        {"hap", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "HAP MOV"), "mov", "mov", "hap", "format=hap", "rgba", "pcm_s16le", ""},
        {"mjpeg", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "Motion JPEG AVI"), "avi", "avi", "mjpeg", "q=2", "yuvj422p", "pcm_s16le", ""},
        {"gif", QT_TRANSLATE_NOOP("ExportPresets", "Video"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "Animated GIF"), "gif", "gif", "gif", "", "pal8", "", ""},
        {"exr_half", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "OpenEXR half float (ZIP)"), "exr", "image2", "exr", "compression=zip16,format=half", "gbrpf32le", "", ""},
        {"exr_float", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "OpenEXR 32-bit float (ZIP)"), "exr", "image2", "exr", "compression=zip16,format=float", "gbrpf32le", "", ""},
        {"dpx10", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "DPX 10-bit"), "dpx", "image2", "dpx", "", "gbrp10le", "", ""},
        {"dpx16", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "DPX 16-bit"), "dpx", "image2", "dpx", "", "rgb48le", "", ""},
        {"tiff16", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "TIFF 16-bit"), "tif", "image2", "tiff", "compression_algo=deflate", "rgb48le", "", ""},
        {"tiff8", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "TIFF 8-bit"), "tif", "image2", "tiff", "compression_algo=deflate", "rgb24", "", ""},
        {"png16", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "PNG 16-bit"), "png", "image2", "png", "", "rgb48be", "", ""},
        {"png8", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "PNG 8-bit"), "png", "image2", "png", "", "rgb24", "", ""},
        {"jpeg", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "JPEG"), "jpg", "image2", "mjpeg", "q=2", "yuvj444p", "", ""},
        {"webp", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "WebP (lossless)"), "webp", "image2", "libwebp", "lossless=1", "bgra", "", ""},
        {"jxl", QT_TRANSLATE_NOOP("ExportPresets", "Image sequence"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "JPEG XL (lossless)"), "jxl", "image2", "libjxl", "distance=0", "rgb48le", "", ""},
        {"wav", QT_TRANSLATE_NOOP("ExportPresets", "Audio only"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "WAV 24-bit"), "wav", "wav", "", "", "", "pcm_s24le", ""},
        {"flac", QT_TRANSLATE_NOOP("ExportPresets", "Audio only"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "FLAC"), "flac", "flac", "", "", "", "flac", ""},
        {"mp3", QT_TRANSLATE_NOOP("ExportPresets", "Audio only"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "MP3 320 kb/s"), "mp3", "mp3", "", "", "", "libmp3lame", "b=320k"},
        {"m4a", QT_TRANSLATE_NOOP("ExportPresets", "Audio only"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "AAC M4A 320 kb/s"), "m4a", "ipod", "", "", "", "aac", "b=320k"},
        {"opus", QT_TRANSLATE_NOOP("ExportPresets", "Audio only"), /*: Keep format and codec names in English. */ QT_TRANSLATE_NOOP("ExportPresets", "Opus"), "opus", "ogg", "", "", "", "libopus", "b=192k"},
    };
    return p;
}

// The frame-number pattern is added AFTER arg(): inside an arg() string Qt reads "%04" as
// place marker 4, and the old "%%04d.%4" came out as "%pngd" (every frame went to one file,
// and the export failed with "Writing packet failed").
QString suggestedOutput(const QString& path, bool isSequence, const Sequence& seq, const ExportPreset* p, const QString& dir) {
    const QFileInfo fi(path);
    const QString base = isSequence ? QString(seq.prefix).remove(QRegularExpression("[._-]+$")) : fi.completeBaseName();
    if (p->sequence()) return QString("%1/%2_%3/%2.").arg(dir, base, p->id) + "%04d." + p->ext;
    return QString("%1/%2_%3.%4").arg(dir, base, p->id, p->ext);
}

const ExportPreset* find(const QString& id) {
    for (const auto& p : all())
        if (id == p.id) return &p;
    return nullptr;
}
}  // namespace ExportPresets

// ------------------------------------------------------------------ exporter

namespace {
// The picture to WxH: fit (black bars), fill (crop the edges) or stretch; square pixels.
QString shapeFilter(QSize size, int fit) {
    const QString W = QString::number(size.width()), H = QString::number(size.height());
    QString f;
    if (fit == 1) f = QString("scale=%1:%2:force_original_aspect_ratio=increase,crop=%1:%2").arg(W, H);
    else if (fit == 2) f = QString("scale=%1:%2").arg(W, H);
    else f = QString("scale=%1:%2:force_original_aspect_ratio=decrease:force_divisible_by=2,pad=%1:%2:(ow-iw)/2:(oh-ih)/2:black").arg(W, H);
    return f + ",setsar=1";
}
}  // namespace

Exporter::Exporter(QObject* parent) : QObject(parent) {}

Exporter::~Exporter() {
    *alive_ = false;  // a probe still running reports to no one
    if (mpv_) {
        mpv_set_wakeup_callback(mpv_, nullptr, nullptr);
        mpv_handle* h = mpv_;
        mpv_ = nullptr;
        std::thread([h] { mpv_terminate_destroy(h); }).join();  // not on the GUI thread: COM
    }
    if (!listFile_.isEmpty()) QFile::remove(listFile_);
    for (const QString& f : pieceLists_) QFile::remove(f);
}

// ------------------------------------------------------------------ encoder setup (export and render)

// A windowless libmpv in encoding mode, with nothing of the user's mpv setup.
void Exporter::createEncoder() {
    mpv_ = mpv_create();
    setOption("config", "no");
    setOption("terminal", "no");
    setOption("ytdl", "no");
    setOption("load-scripts", "no");
    if (const QString log = qEnvironmentVariable("COREPLAY_MPV_LOG"); !log.isEmpty()) {
        setOption("log-file", log + ".export");   // the export's own libmpv log, next to the player's
        setOption("msg-level", "all=v");
    }
}

// Sets an option before the start; every one (and a refusal) goes in lastOptions().
void Exporter::setOption(const QByteArray& k, const QString& v) {
    const int rc = mpv_set_option_string(mpv_, k.constData(), v.toUtf8().constData());
    options_ << QString("%1=%2%3").arg(QString::fromUtf8(k), v, rc < 0 ? QString(" [REJECTED: %1]").arg(mpv_error_string(rc)) : QString());
}

// Starts the encoder set up above: its warnings, its position and its end reach drain().
bool Exporter::runEncoder() {
    setOption("msg-level", "all=warn");
    // Diagnostics: COREPLAY_EXPORT_LOG=<file> writes mpv's full log of the export.
    if (qEnvironmentVariableIsSet("COREPLAY_EXPORT_LOG")) {
        setOption("log-file", qEnvironmentVariable("COREPLAY_EXPORT_LOG"));
        setOption("msg-level", "all=v");
    }
    if (mpv_initialize(mpv_) < 0) return false;
    mpv_request_log_messages(mpv_, "warn");
    mpv_observe_property(mpv_, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_set_wakeup_callback(mpv_, [](void* ctx) {
        auto* self = static_cast<Exporter*>(ctx);
        QMetaObject::invokeMethod(self, [self] { self->drain(); }, Qt::QueuedConnection);
    }, this);
    return true;
}

bool Exporter::start(const ExportJob& job, QString* error) {
    if (!job.pieces.isEmpty()) return startPieces(job, error);
    pieceInfo_.clear();
    const ExportPreset* p = ExportPresets::find(job.presetId);
    if (!p) { *error = tr("Unknown export format"); return false; }
    job_ = job;
    if (p->sequence()) job_.output = ExportPresets::framePattern(job.output);  // whatever name the user typed
    cancelled_ = false;
    options_.clear();
    lastError_.clear();

    QString input = QFileInfo(job.input).absoluteFilePath();
    if (job.isSequence) {
        // A list of every frame in the range; a missing frame repeats the one before
        // it, so the timing never shifts.
        const Sequence& s = job.seq;
        int i0 = 0, i1 = s.count() - 1;
        if (job.start >= 0) i0 = std::clamp(int(std::llround(job.start * job.fps.value())), 0, i1);
        if (job.end >= 0) i1 = std::clamp(int(std::llround(job.end * job.fps.value())) - 1, i0, s.count() - 1);
        QTemporaryFile tf(QDir::tempPath() + "/coreplay_export_XXXXXX.txt");
        tf.setAutoRemove(false);
        if (!tf.open()) { *error = tr("Cannot write the frame list"); return false; }
        QString last;
        for (int i = i0; i <= i1; ++i) {
            if (s.present[size_t(i)]) last = s.pathFor(s.first + i);
            if (last.isEmpty()) {  // the range starts on missing frames: use the next real one
                for (int k = i; k <= i1 && last.isEmpty(); ++k)
                    if (s.present[size_t(k)]) last = s.pathFor(s.first + k);
            }
            tf.write((QDir::toNativeSeparators(last) + "\n").toUtf8());
        }
        listFile_ = tf.fileName();
        input = "mf://@" + QDir::fromNativeSeparators(listFile_);
        span_ = (i1 - i0 + 1) / job.fps.value();
    }

    createEncoder();
    auto opt = [this](const QByteArray& k, const QString& v) { setOption(k, v); };
    opt("o", QDir::toNativeSeparators(job_.output));
    if (!job.muxer.isEmpty()) opt("of", job.muxer);
    else if (*p->of) opt("of", p->of);
    if (p->sequence()) opt("ofopts", QString("start_number=%1").arg(job.startNumber));
    if (*p->ovc) {
        opt("ovc", p->ovc);
    } else {
        opt("vid", "no");
    }
    if (*p->oac && job.includeAudio && !job.isSequence) {
        opt("oac", p->oac);
        if (!job.audioOpts.isEmpty()) opt("oacopts", job.audioOpts);
        else if (*p->oacopts) opt("oacopts", p->oacopts);
        // Editorial deliveries (ProRes / DNxHR / CineForm MOV) use 48 kHz.
        if (job.sampleRate > 0) opt("audio-samplerate", QString::number(job.sampleRate));
        else if (QByteArray(p->oac).startsWith("pcm_") && QByteArray(p->of) != "wav" && QByteArray(p->of) != "avi")
            opt("audio-samplerate", "48000");
    } else {
        opt("aid", "no");
    }
    if (job.isSequence) opt("mf-fps", QString::number(job.fps.value(), 'g', 17));
    if (!job.isSequence && job.start >= 0) opt("start", QString::number(job.start, 'f', 6));
    if (!job.isSequence && job.end >= 0) opt("end", QString::number(job.end, 'f', 6));
    opt("hwdec", "auto-copy-safe");

    // Video filters: colour (baked .cube) -> RGB->YUV with an explicit matrix -> encoder format.
    QStringList graph;
    bool rgb = job.isSequence;  // sequences decode to RGB
    if (*p->ovc && job.colour.kind != LutChoice::None) {
        QString err;
        QString cube = Lut::bakeCube(job.colour, &err);
        if (cube.isEmpty()) { *error = tr("Cannot bake the colour transform: %1").arg(err); discard(); return false; }
        cube = QDir::fromNativeSeparators(cube);
        cube.replace(":", "\\:");
        graph << QString("lut3d=file='%1':interp=tetrahedral").arg(cube);
        rgb = true;
    }
    // The grade: on the picture as shown, so after the colour (a .cube of the same maths
    // as the viewer's shader, Grade::apply).
    if (*p->ovc && !job.grade.isIdentity()) {
        QString err;
        QString cube = job.grade.bakeCube(&err);
        if (cube.isEmpty()) { *error = tr("Cannot bake the grade: %1").arg(err); discard(); return false; }
        cube = QDir::fromNativeSeparators(cube);
        cube.replace(":", "\\:");
        graph << QString("lut3d=file='%1':interp=tetrahedral").arg(cube);
        rgb = true;
    }
    // Render settings: another picture size and frame rate.
    if (*p->ovc && job.size.isValid() && !job.size.isEmpty()) {
        QSize sz = job.size;
        if (p->yuv() || QByteArray(p->pixfmt) == "p010le") sz = QSize(sz.width() & ~1, sz.height() & ~1);
        graph << shapeFilter(sz, job.fit);
    }
    if (*p->ovc && job.outFps.valid() && !p->sequence()) graph << QString("fps=%1/%2").arg(job.outFps.num).arg(job.outFps.den);
    QString primaries = "bt709", trc = "bt709", matrix = "bt709";
    if (job.colourTarget == "Rec.2020") { primaries = "bt2020"; matrix = "bt2020nc"; trc = "bt709"; }
    else if (job.colourTarget == "sRGB") { trc = "iec61966-2-1"; }
    if (*p->ovc) {
        const QString pix = p->pixfmt;
        if (pix == "pal8") {
            graph << "split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a";
        } else {
            if (rgb && (p->yuv() || pix == "p010le"))
                graph << QString("scale=out_color_matrix=%1:out_range=%2")
                             .arg(matrix == "bt2020nc" ? "bt2020" : "bt709", pix.startsWith("yuvj") ? "pc" : "tv");
            graph << "format=" + pix;
        }
        opt("vf", "lavfi=[" + graph.join(',') + "]");
        QStringList vo = (job.videoOpts.isEmpty() ? QString(p->ovcopts) : job.videoOpts).split(',', Qt::SkipEmptyParts);
        if (rgb && (p->yuv() || pix == "p010le"))  // tag what the picture now is
            vo << "color_primaries=" + primaries << "color_trc=" + trc << "colorspace=" + matrix;
        // Encoder time base 1/120000: every common rate is a whole number of ticks
        // (23.976 = 5005, 25 = 4800, 29.97 = 4004, 59.94 = 2002, 119.88 = 1001) and it is
        // finer than any frame rate. mpv's default, 1/24000, cannot hold 29.97 exactly.
        vo << "time_base=1/120000";
        opt("ovcopts", vo.join(','));
    }

    // Subtitles: burned in by mpv's encoder output when shown, with the player's style.
    if (*p->ovc && job.burnSubtitles) {
        if (!job.subtitleFiles.isEmpty()) {
            QStringList files;
            for (const QString& f : job.subtitleFiles) files << QDir::toNativeSeparators(f);
#ifdef Q_OS_WIN
            opt("sub-files", files.join(';'));
#else
            opt("sub-files", files.join(':'));
#endif
        }
        if (!job.subtitleFiles.isEmpty()) {
            // Track numbers differ between instances: pick the file by name once it is
            // loaded, while the encoder waits paused.
            opt("pause", "yes");
            pickSubtitle_ = true;
        } else {
            opt("sid", job.subtitleTrack.isEmpty() ? "auto" : job.subtitleTrack);
        }
        opt("sub-visibility", "yes");
        for (const auto& [k, v] : job.subStyle.mpvOptions()) opt(k, v);
    } else {
        opt("sid", "no");
        opt("sub-auto", "no");
    }
    if (!runEncoder()) {
        *error = tr("The encoder did not start: %1").arg(options_.join(' '));
        discard();
        return false;
    }
    if (!job.isSequence) span_ = 0;
    const QByteArray in = input.toUtf8();
    const char* cmd[] = {"loadfile", in.constData(), nullptr};
    mpv_command(mpv_, cmd);
    return true;
}

void Exporter::cancel() {
    if (probing_) {
        cancelled_ = true;   // the encode does not start once the probe is back
        return;
    }
    if (!mpv_) return;
    cancelled_ = true;
    const char* cmd[] = {"stop", nullptr};
    mpv_command_async(mpv_, 0, cmd);
}

void Exporter::drain() {
    while (mpv_) {
        mpv_event* e = mpv_wait_event(mpv_, 0);
        if (e->event_id == MPV_EVENT_NONE) break;
        if (e->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto* pr = static_cast<mpv_event_property*>(e->data);
            if (pr->format != MPV_FORMAT_DOUBLE || !pr->data) continue;
            const double v = *static_cast<double*>(pr->data);
            if (!pieceInfo_.isEmpty()) {
                if (QByteArray(pr->name) == "time-pos" && span_ > 0 && piecesDone_ < pieceInfo_.size()) {
                    const double cur = std::max(0.0, v - pieceInfo_[piecesDone_].start);
                    emit progress(std::clamp((doneLength_ + std::min(cur, pieceInfo_[piecesDone_].length)) / span_, 0.0, 1.0));
                }
                continue;
            }
            if (QByteArray(pr->name) == "duration" && span_ <= 0) {
                const double a = job_.start >= 0 ? job_.start : 0.0;
                const double b = job_.end >= 0 ? std::min(job_.end, v) : v;
                span_ = std::max(1e-6, b - a);
            } else if (QByteArray(pr->name) == "time-pos" && span_ > 0) {
                const double a = job_.isSequence ? 0.0 : std::max(0.0, job_.start);
                emit progress(std::clamp((v - a) / span_, 0.0, 1.0));
            }
        } else if (e->event_id == MPV_EVENT_LOG_MESSAGE) {
            auto* m = static_cast<mpv_event_log_message*>(e->data);
            // Keep the last few warnings: mpv's own end reason is often just "something happened".
            const QString line = QString("%1: %2").arg(QString::fromUtf8(m->prefix), QString::fromUtf8(m->text).trimmed());
            QStringList recent = lastError_.split(" | ", Qt::SkipEmptyParts);
            recent << line;
            while (recent.size() > 3) recent.removeFirst();
            lastError_ = recent.join(" | ");
            // An encoder that cannot start (e.g. NVENC without an NVIDIA driver). libmpv 0.41
            // then ends the file, but 0.39 drops the video and waits for ever: fail it here.
            if (m->log_level == MPV_LOG_LEVEL_FATAL && !cancelled_) {
                finish(false, tr("Export failed: %1").arg(lastError_));
                return;
            }
        } else if (e->event_id == MPV_EVENT_FILE_LOADED && pickSubtitle_) {
            pickSubtitle_ = false;
            int64_t n = 0;
            mpv_get_property(mpv_, "track-list/count", MPV_FORMAT_INT64, &n);
            const QString want = QFileInfo(job_.subtitleFiles.first()).absoluteFilePath();
            for (int64_t i = 0; i < n; ++i) {
                auto prop = [&](const char* f) {
                    char* s = mpv_get_property_string(mpv_, QString("track-list/%1/%2").arg(i).arg(f).toUtf8().constData());
                    const QString v = s ? QString::fromUtf8(s) : QString();
                    mpv_free(s);
                    return v;
                };
                if (prop("type") != "sub") continue;
                const QString ext = prop("external-filename");
                if (!ext.isEmpty() && QFileInfo(ext).absoluteFilePath().compare(want, Qt::CaseInsensitive) == 0) {
                    mpv_set_property_string(mpv_, "sid", prop("id").toUtf8().constData());
                    subtitleId_ = prop("id");
                    break;
                }
            }
            mpv_set_property_string(mpv_, "pause", "no");
        } else if (e->event_id == MPV_EVENT_END_FILE) {
            auto* ef = static_cast<mpv_event_end_file*>(e->data);
            if (!pieceInfo_.isEmpty() && !cancelled_ && ef->reason == MPV_END_FILE_REASON_EOF) {
                if (piecesDone_ < pieceInfo_.size()) doneLength_ += pieceInfo_[piecesDone_].length;
                if (++piecesDone_ < pieceInfo_.size()) continue;   // the next piece follows
                finish(true, tr("Rendered %1").arg(QDir::toNativeSeparators(job_.output)));
                return;
            }
            if (cancelled_) finish(false, pieceInfo_.isEmpty() ? tr("Export cancelled") : tr("Render cancelled"));
            else if (ef->reason == MPV_END_FILE_REASON_EOF) finish(true, tr("Exported %1").arg(QDir::toNativeSeparators(job_.output)));
            else finish(false, tr("Export failed: %1").arg(lastError_.isEmpty() ? QString(mpv_error_string(ef->error)) : lastError_));
            return;
        }
    }
}

// A start that failed: free everything, report nothing (start() returns the error).
void Exporter::discard() {
    if (mpv_) {
        mpv_handle* h = mpv_;
        mpv_ = nullptr;
        std::thread([h] { mpv_terminate_destroy(h); }).join();
    }
    if (!listFile_.isEmpty()) {
        QFile::remove(listFile_);
        listFile_.clear();
    }
    for (const QString& f : pieceLists_) QFile::remove(f);
    pieceLists_.clear();
}

void Exporter::finish(bool ok, const QString& msg) {
    if (mpv_) {
        mpv_set_wakeup_callback(mpv_, nullptr, nullptr);
        mpv_handle* h = mpv_;
        mpv_ = nullptr;
        // Terminating flushes and closes the output file; off the GUI thread (COM).
        std::thread([h] { mpv_terminate_destroy(h); }).join();
    }
    if (!listFile_.isEmpty()) {
        QFile::remove(listFile_);
        listFile_.clear();
    }
    for (const QString& f : pieceLists_) QFile::remove(f);
    pieceLists_.clear();
    if (!ok && cancelled_ && !ExportPresets::find(job_.presetId)->sequence()) QFile::remove(job_.output);
    if (ok) {
        const QString ext = QFileInfo(job_.output).suffix().toLower();
        if (ext == "mp4" || ext == "mov" || ext == "m4v") {
            const QString err = MovFix::fixLastVideoSampleDuration(job_.output);
            if (!err.isEmpty()) {
                ok = false;
                emit progress(1.0);
                emit finished(false, tr("Exported, but the last frame's duration could not be set: %1").arg(err));
                return;
            }
        }
    }
    if (ok) emit progress(1.0);
    emit finished(ok, msg);
}

// ------------------------------------------------------------------ render (pieces)

namespace {
// The rate as a fraction: the common NTSC rates exactly, others to 1/1000.
Rational rateOf(double fps) {
    if (fps <= 0) return {24, 1};
    for (const Rational r : {Rational{24000, 1001}, Rational{30000, 1001}, Rational{60000, 1001}, Rational{120000, 1001}})
        if (std::abs(fps - r.value()) < 0.002) return r;
    if (std::abs(fps - std::round(fps)) < 0.001) return {int(std::lround(fps)), 1};
    return {int(std::lround(fps * 1000)), 1000};
}

// mpv's quoting of an option value inside a loadfile option list: %<bytes>%value.
QString quoted(const QString& v) { return "%" + QString::number(v.toUtf8().size()) + "%" + v; }

QString cubeFilter(const QString& file) {
    QString c = QDir::fromNativeSeparators(file);
    c.replace(":", "\\:");
    return "lut3d=file='" + c + "':interp=tetrahedral";
}

// Opens each piece's file in a windowless mpv (no picture, no sound) and reads its size,
// frame rate, length and whether it has sound. Off the GUI thread.
QList<PieceProbe> probePieces(const Segments& pieces) {
    QList<PieceProbe> out;
    mpv_handle* h = mpv_create();
    if (!h) {
        PieceProbe p;
        p.error = "libmpv";
        out << p;
        return out;
    }
    const std::pair<const char*, const char*> base[] = {
        {"config", "no"}, {"terminal", "no"}, {"ytdl", "no"}, {"load-scripts", "no"}, {"vo", "null"}, {"ao", "null"},
        {"pause", "yes"}, {"idle", "yes"}, {"sid", "no"}, {"sub-auto", "no"}, {"audio-file-auto", "no"}, {"msg-level", "all=no"}};
    for (const auto& [k, v] : base) mpv_set_option_string(h, k, v);
    mpv_initialize(h);
    QHash<QString, PieceProbe> seen;
    for (const Segment& g : pieces) {
        const bool seq = SequenceScanner::isImageFile(g.path);
        if (seen.contains(g.path)) {
            out << seen.value(g.path);
            continue;
        }
        PieceProbe pr;
        const QByteArray url = QDir::toNativeSeparators(g.path).toUtf8();
        const char* cmd[] = {"loadfile", url.constData(), "replace", nullptr};
        mpv_command(h, cmd);
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < until) {
            mpv_event* e = mpv_wait_event(h, 0.1);
            if (e->event_id == MPV_EVENT_FILE_LOADED) { pr.ok = true; break; }
            if (e->event_id == MPV_EVENT_END_FILE) {
                auto* ef = static_cast<mpv_event_end_file*>(e->data);
                if (ef->reason == MPV_END_FILE_REASON_ERROR) { pr.error = mpv_error_string(ef->error); break; }
            }
        }
        if (pr.ok) {
            int64_t w = 0, hh = 0, n = 0;
            mpv_get_property(h, "width", MPV_FORMAT_INT64, &w);
            mpv_get_property(h, "height", MPV_FORMAT_INT64, &hh);
            mpv_get_property(h, "container-fps", MPV_FORMAT_DOUBLE, &pr.fps);
            mpv_get_property(h, "duration", MPV_FORMAT_DOUBLE, &pr.duration);
            mpv_get_property(h, "track-list/count", MPV_FORMAT_INT64, &n);
            for (int64_t i = 0; i < n; ++i) {
                char* t = mpv_get_property_string(h, QString("track-list/%1/type").arg(i).toUtf8().constData());
                if (t && QByteArray(t) == "audio") pr.audio = true;
                mpv_free(t);
            }
            pr.width = int(w);
            pr.height = int(hh);
            if (pr.width <= 0 || pr.height <= 0) { pr.ok = false; pr.error = "no picture"; }
            if (seq) pr.audio = false;
        } else if (pr.error.isEmpty()) {
            pr.error = "timed out";
        }
        seen.insert(g.path, pr);
        out << pr;
    }
    mpv_terminate_destroy(h);
    return out;
}
}  // namespace

bool Exporter::startPieces(const ExportJob& job, QString* error) {
    const ExportPreset* p = ExportPresets::find(job.presetId);
    if (!p || p->sequence() || p->audioOnly()) {
        *error = tr("Choose a video format to render to");
        return false;
    }
    job_ = job;
    cancelled_ = false;
    options_.clear();
    lastError_.clear();
    pieceInfo_.clear();
    piecesDone_ = 0;
    doneLength_ = 0;
    span_ = 0;
    outSize_ = {};
    probing_ = true;
    const Segments pieces = job.pieces;
    std::shared_ptr<bool> alive = alive_;
    std::thread([this, pieces, alive] {
        const QList<PieceProbe> probes = probePieces(pieces);
        QMetaObject::invokeMethod(qApp, [this, probes, alive] {
            if (!*alive) return;
            probing_ = false;
            encodePieces(probes);
        }, Qt::QueuedConnection);
    }).detach();
    return true;
}

void Exporter::encodePieces(const QList<PieceProbe>& probes) {
    const ExportJob& job = job_;
    const ExportPreset* p = ExportPresets::find(job.presetId);
    if (cancelled_) { finish(false, tr("Render cancelled")); return; }
    for (int i = 0; i < probes.size(); ++i)
        if (!probes[i].ok) {
            finish(false, tr("Cannot open %1: %2").arg(QDir::toNativeSeparators(job.pieces.value(i).path), probes[i].error));
            return;
        }
    const bool wantAudio = *p->oac && job.includeAudio;
    const int sampleRate = job.sampleRate > 0 ? job.sampleRate : 48000;
    const QString pix = p->pixfmt;
    const bool yuvOut = p->yuv() || pix == "p010le";

    // One picture size and one frame rate for all: the settings', else the first piece's.
    const PieceProbe& first = probes.first();
    QSize size = job.size.isValid() && !job.size.isEmpty() ? job.size : QSize(first.width, first.height);
    if (yuvOut) size = QSize(size.width() & ~1, size.height() & ~1);
    outSize_ = size;
    Rational rate = job.outFps;
    if (!rate.valid()) {
        const Segment& g = job.pieces.first();
        rate = SequenceScanner::isImageFile(g.path) ? rateOf(g.fps > 0 ? g.fps : 24.0) : rateOf(first.fps);
    }
    const QString shape = shapeFilter(size, job.fit) + QString(",fps=%1/%2").arg(rate.num).arg(rate.den);

    // Baked .cube files: one per LUT / grade.
    QHash<QString, QString> cubes;
    auto cubeFor = [&](const QString& key, const std::function<QString(QString*)>& make) -> QString {
        if (cubes.contains(key)) return cubes.value(key);
        QString err;
        const QString c = make(&err);
        if (c.isEmpty()) lastError_ = err;
        cubes.insert(key, c);
        return c;
    };

    double total = 0;
    for (int i = 0; i < job.pieces.size(); ++i) {
        const Segment& g = job.pieces[i];
        const PieceProbe& pr = probes[i];
        PieceInfo info;
        QStringList opts;
        bool rgb = false;
        QStringList chain;
        if (SequenceScanner::isImageFile(g.path)) {
            // the frames of the range, as a list; a missing frame repeats the one before it
            const Sequence s = SequenceScanner::scan(g.path);
            const double fps = g.fps > 0 ? g.fps : 24.0;
            int i0 = 0, i1 = s.count() - 1;
            if (g.in >= 0) i0 = std::clamp(int(std::llround(g.in * fps)), 0, i1);
            if (g.out >= 0) i1 = std::clamp(int(std::llround(g.out * fps)) - 1, i0, s.count() - 1);
            QTemporaryFile tf(QDir::tempPath() + "/coreplay_render_XXXXXX.txt");
            tf.setAutoRemove(false);
            if (!tf.open()) { finish(false, tr("Cannot write the frame list")); return; }
            QString last;
            for (int k = i0; k <= i1; ++k) {
                if (s.present[size_t(k)]) last = s.pathFor(s.first + k);
                if (last.isEmpty())
                    for (int m = k; m <= i1 && last.isEmpty(); ++m)
                        if (s.present[size_t(m)]) last = s.pathFor(s.first + m);
                tf.write((QDir::toNativeSeparators(last) + "\n").toUtf8());
            }
            pieceLists_ << tf.fileName();
            info.url = "mf://@" + QDir::fromNativeSeparators(tf.fileName());
            info.sequence = true;
            info.start = 0;
            info.length = (i1 - i0 + 1) / fps;
            opts << "mf-fps=" + QString::number(fps, 'g', 17);
            rgb = true;
            if (job.seqColour.kind != LutChoice::None) {
                const QString c = cubeFor("seq", [&](QString* e) { return Lut::bakeCube(job.seqColour, e); });
                if (!c.isEmpty()) chain << cubeFilter(c);
            }
        } else {
            info.url = QDir::toNativeSeparators(g.path);
            const double a = std::max(0.0, g.in);
            const double b = g.out >= 0 ? (pr.duration > 0 ? std::min(g.out, pr.duration) : g.out) : pr.duration;
            info.start = a;
            info.length = std::max(0.0, b - a);
            if (g.in >= 0) opts << "start=" + QString::number(a, 'f', 6);
            if (g.out >= 0) opts << "end=" + QString::number(b, 'f', 6);
            if (job.movieColour.kind != LutChoice::None) {
                const QString c = cubeFor("movie", [&](QString* e) { return Lut::bakeCube(job.movieColour, e); });
                if (!c.isEmpty()) {
                    chain << cubeFilter(c);
                    rgb = true;
                }
            }
        }
        const Grade grade = job.grades.value(g.path);
        if (!grade.isIdentity()) {
            const QString c = cubeFor("grade:" + g.path, [&](QString* e) { return grade.bakeCube(e); });
            if (!c.isEmpty()) {
                chain << cubeFilter(c);
                rgb = true;
            }
        }
        chain << shape;
        if (pix == "pal8") {
            chain << "split[a][b];[a]palettegen=stats_mode=full[p];[b][p]paletteuse=dither=sierra2_4a";
        } else {
            if (rgb && yuvOut) chain << QString("scale=out_color_matrix=bt709:out_range=%1").arg(pix.startsWith("yuvj") ? "pc" : "tv");
            chain << "format=" + pix;
        }
        const QString graph = chain.join(',');
        if (wantAudio && !pr.audio) {
            // no sound in this piece: silence of its length, so the sound stays in step
            opts << "lavfi-complex=" + quoted(QString("[vid1]%1[vo];anullsrc=r=%2:cl=stereo,atrim=end=%3[ao]")
                                                  .arg(graph).arg(sampleRate).arg(info.length, 0, 'f', 6));
        } else {
            opts << "vf=" + quoted("lavfi=[" + graph + "]");
            // The sound exactly as long as the piece: mpv's end= stops the picture on time
            // but lets the sound run on (a cut piece came out ~0.3 s long, and every piece
            // after it late); a sound track shorter than its picture is padded.
            if (wantAudio)
                opts << "af=" + quoted(QString("lavfi=[apad=whole_dur=%1,atrim=duration=%1]").arg(info.length, 0, 'f', 6));
        }
        info.options = opts.join(',');
        total += info.length;
        pieceInfo_ << info;
    }
    span_ = std::max(1e-6, total);

    createEncoder();
    auto opt = [this](const QByteArray& k, const QString& v) { setOption(k, v); };
    opt("o", QDir::toNativeSeparators(job.output));
    opt("of", job.muxer.isEmpty() ? QString(p->of) : job.muxer);
    opt("ovc", p->ovc);
    QStringList vo = (job.videoOpts.isEmpty() ? QString(p->ovcopts) : job.videoOpts).split(',', Qt::SkipEmptyParts);
    if (yuvOut) vo << "color_primaries=bt709" << "color_trc=bt709" << "colorspace=bt709";
    vo << "time_base=1/120000";
    opt("ovcopts", vo.join(','));
    if (wantAudio) {
        opt("oac", p->oac);
        const QString ao = job.audioOpts.isEmpty() ? QString(p->oacopts) : job.audioOpts;
        if (!ao.isEmpty()) opt("oacopts", ao);
        opt("audio-samplerate", QString::number(sampleRate));
        opt("audio-channels", "stereo");
        opt("gapless-audio", "yes");
    } else {
        opt("aid", "no");
    }
    opt("sid", "no");
    opt("sub-auto", "no");
    opt("audio-file-auto", "no");
    opt("hwdec", "auto-copy-safe");
    if (!runEncoder()) {
        finish(false, tr("The encoder did not start: %1").arg(options_.join(' ')));
        return;
    }
    for (const PieceInfo& info : pieceInfo_) {
        const QByteArray u = info.url.toUtf8(), o = info.options.toUtf8();
        const char* cmd[] = {"loadfile", u.constData(), "append-play", "-1", o.constData(), nullptr};
        const int rc = mpv_command(mpv_, cmd);
        options_ << QString("piece %1 [%2]%3").arg(info.url, info.options, rc < 0 ? QString(" [REJECTED: %1]").arg(mpv_error_string(rc)) : QString());
        if (rc < 0) {
            finish(false, tr("Render failed: %1").arg(mpv_error_string(rc)));
            return;
        }
    }
}

