#pragma once
// Export / transcode the current clip with a second, windowless libmpv in encoding
// mode: decode -> (LUT or colour view) -> (burned-in subtitles) -> encoder.
#include <QObject>
#include <QStringList>
#include <memory>

#include <QHash>
#include <QSize>

#include "Clip.h"
#include "Engine.h"
#include "Grade.h"
#include "Lut.h"
#include "Subtitles.h"
#include "seq/Sequence.h"

struct mpv_handle;

struct ExportPreset {
    const char* id;
    const char* group;     // "Video", "Image sequence", "Audio only"
    const char* label;
    const char* ext;
    const char* of;        // container / muxer ("" = from the extension)
    const char* ovc;       // video encoder ("" = none)
    const char* ovcopts;
    const char* pixfmt;    // format the encoder gets
    const char* oac;       // audio encoder ("" = none)
    const char* oacopts;
    bool sequence() const;
    bool audioOnly() const;
    bool yuv() const;
};

namespace ExportPresets {
const std::vector<ExportPreset>& all();
const ExportPreset* find(const QString& id);
// A sequence output name as the encoder needs it: exactly one %0Nd frame field. "####" (as in
// Nuke and RV) becomes %04d; a name with no frame field gets ".%04d" before its extension;
// any other "%" is written as "%%" so it stays a plain character.
QString framePattern(const QString& output);
// <dir>/<base>_<preset>.<ext>, or for a sequence <dir>/<base>_<preset>/<base>.%04d.<ext>.
QString suggestedOutput(const QString& path, bool isSequence, const Sequence& seq, const ExportPreset* p, const QString& dir);
}

struct ExportJob {
    QString input;              // movie path, or the first frame of a sequence
    bool isSequence = false;
    Sequence seq;
    Rational fps;
    double start = -1, end = -1;  // seconds; -1 = from the start / to the end
    QString presetId;
    QString output;             // file, or for sequences a pattern with %04d
    int startNumber = 1001;     // first output frame number (sequences)
    LutChoice colour;           // baked into the picture (None = untouched)
    QString colourTarget;       // "sRGB", "Rec.709", "Rec.2020": tags of the result
    Grade grade;                // baked after the colour (identity = none)
    QString muxer;              // container override ("" = the preset's); Save keeps the file's own
    bool includeAudio = true;
    bool burnSubtitles = false;
    QStringList subtitleFiles;  // the external subtitle file to burn (empty: the movie's own track)
    QString subtitleTrack;      // mpv sid of the movie's own subtitle track
    SubStyle subStyle;

    // Render settings, also for one clip: picture size (empty = the source's) with its
    // shape, frame rate, the encoder's options. With pieces (Render Selected / Render
    // Shelf), these pieces one after the other into one file: input, start, end, colour
    // and grade above are then unused; every piece is scaled to one size and rate, and a
    // piece with no sound gets silence.
    Segments pieces;
    QHash<QString, Grade> grades;   // a piece's grade, by its path
    LutChoice movieColour;          // the LUT on movies (None = untouched)
    LutChoice seqColour;            // the colour view on sequences (None = untouched)
    QSize size;                     // empty = the first piece's
    int fit = 0;                    // 0 fit (bars), 1 fill (crop), 2 stretch
    Rational outFps;                // invalid = the first piece's
    QString videoOpts, audioOpts;   // the encoder's options (empty = the preset's)
    int sampleRate = 0;             // 0 = the format's own (48 kHz for editorial MOV)
};

// What a piece's file is: found by a quick, windowless open before a render.
struct PieceProbe {
    bool ok = false;
    QString error;
    int width = 0, height = 0;
    double fps = 0, duration = 0;
    bool audio = false;
};

class Exporter : public QObject {
    Q_OBJECT
public:
    explicit Exporter(QObject* parent = nullptr);
    ~Exporter() override;
    bool start(const ExportJob& job, QString* error);
    void cancel();
    bool running() const { return mpv_ != nullptr || probing_; }
    bool wasCancelled() const { return cancelled_; }  // the last job ended by cancel()
    QString lastOptions() const { return options_.join(' '); }  // for the log / tests
    QString burnedSubtitleId() const { return subtitleId_; }
    // Render jobs: what the pieces were found to be (the tests).
    QSize renderSize() const { return outSize_; }
    double renderSpan() const { return span_; }

signals:
    void progress(double fraction);
    void finished(bool ok, const QString& message);

private:
    struct PieceInfo {
        QString url, options;
        double start = 0, length = 0;
        bool sequence = false;
    };
    void createEncoder();
    void setOption(const QByteArray& k, const QString& v);
    bool runEncoder();
    bool startPieces(const ExportJob& job, QString* error);
    void encodePieces(const QList<PieceProbe>& probes);
    void drain();
    void finish(bool ok, const QString& msg);
    void discard();
    mpv_handle* mpv_ = nullptr;
    ExportJob job_;
    QString listFile_;
    double span_ = 0;
    bool cancelled_ = false;
    QStringList options_;
    QString lastError_;
    bool pickSubtitle_ = false;
    QString subtitleId_;
    QList<PieceInfo> pieceInfo_;
    QStringList pieceLists_;     // frame lists of sequence pieces (removed at the end)
    int piecesDone_ = 0;
    double doneLength_ = 0;
    QSize outSize_;
    bool probing_ = false;
    std::shared_ptr<bool> alive_ = std::make_shared<bool>(true);
};
