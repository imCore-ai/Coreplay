#pragma once
// Render Video: one window for every render.
//   Render In and Out - the playing clip between its in and out points (I / O); with
//                       neither set, the whole clip (or the cut piece that plays).
//   Render Selected  - the blocks selected on the shelf, one after the other.
//   Render Shelf     - every block on the shelf, one after the other, as one movie.
// The same settings for all: format and codec (movies, image sequences, sound only),
// quality or bitrate, encoder speed, picture size, frame rate, sound, colour, subtitles.
// The encode itself is Exporter's (Export.h).
#include <QDialog>
#include <QSize>
#include <QString>

#include "Engine.h"

struct ExportPreset;

struct RenderSettings {
    QString presetId = "h264";     // one of Export's presets (container + codec)
    bool bitrateMode = false;      // false: constant quality; true: a target bitrate
    int quality = 1;               // 0 best, 1 high, 2 medium, 3 low
    int bitrateKbps = 12000;
    int speed = 5;                 // 0 fastest .. 8 slowest (x264 names: ultrafast .. veryslow)
    int width = 0, height = 0;     // 0 = the source's
    int fit = 0;                   // 0 fit (black bars), 1 fill (crop), 2 stretch
    Rational fps;                  // invalid = the source's
    bool audio = true;
    int audioKbps = 320;
    int sampleRate = 0;            // 0 = the format's own
    bool bakeGrade = true;         // each clip's colour grade
    bool applyLut = true;          // the LUT / colour view that is on

    static RenderSettings load();
    void save() const;
    const ExportPreset* preset() const;

    // What the codec can be told: a quality scale, a bitrate, an encoder speed.
    static bool hasQuality(const ExportPreset* p);
    static bool hasBitrate(const ExportPreset* p);
    static bool hasSpeed(const ExportPreset* p);
    static bool hasAudioBitrate(const ExportPreset* p);
    // The encoder options for these settings ("" = the preset's own).
    QString videoOptions() const;
    QString audioOptions() const;
    QString summary() const;       // one line, for messages and the log
};

// What can be rendered now, for the window.
struct RenderSource {
    struct Choice {
        bool enabled = false;
        QString summary;           // what it renders, shown under the choice
        QString name;              // the suggested file name (no folder, no extension)
        QString dir;               // ... and its folder
    };
    Choice choice[3];              // In and Out, Selected, Shelf
    int initial = 0;
    QSize size;                    // the playing clip's picture
    bool clipIsSequence = false;   // the playing clip (Render In and Out) is an image sequence
    int firstFrame = 1001;         // its first frame number
    bool clipHasAudio = true;
    bool canBurnSubtitles = false; // the playing movie shows subtitles
    int colourKind = 0;            // what colour transform is on: 0 none, 1 a LUT, 2 a colour view
    QString colourName;            // ... its name
};

class RenderDialog : public QDialog {
    Q_OBJECT
public:
    enum What { InOut = 0, Selected = 1, Shelf = 2 };
    RenderDialog(const RenderSource& src, QWidget* parent = nullptr);
    What what() const;
    RenderSettings settings() const;
    QString output() const;
    bool burnSubtitles() const;
    int startNumber() const;
    // The name the window suggests for this choice and format.
    static QString suggestion(const RenderSource::Choice& c, const ExportPreset* p);

private:
    void sync();                   // enables what the choice and the format can use
    void updateOutput();
    RenderSource src_;
    class QButtonGroup* what_ = nullptr;
    class QLabel* whatNote_ = nullptr;
    class QComboBox* format_ = nullptr;
    class QComboBox* rate_ = nullptr;
    class QComboBox* quality_ = nullptr;
    class QSpinBox* bitrate_ = nullptr;
    class QComboBox* speed_ = nullptr;
    class QComboBox* size_ = nullptr;
    class QSpinBox* w_ = nullptr;
    class QSpinBox* h_ = nullptr;
    class QLabel* x_ = nullptr;
    class QComboBox* fit_ = nullptr;
    class QComboBox* fps_ = nullptr;
    class QCheckBox* audio_ = nullptr;
    class QComboBox* abitrate_ = nullptr;
    class QComboBox* srate_ = nullptr;
    class QCheckBox* grade_ = nullptr;
    class QCheckBox* lut_ = nullptr;
    class QCheckBox* subs_ = nullptr;
    class QSpinBox* startNum_ = nullptr;
    class QLineEdit* path_ = nullptr;
    class QLabel* note_ = nullptr;
    QString lastAuto_;
};
