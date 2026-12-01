#include "Render.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QButtonGroup>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "Export.h"

namespace {
const char* kSpeedNames[] = {"ultrafast", "superfast", "veryfast", "faster", "fast", "medium", "slow", "slower", "veryslow"};

QByteArray codecOf(const ExportPreset* p) { return p ? QByteArray(p->ovc) : QByteArray(); }
bool isNvenc(const QByteArray& c) { return c.endsWith("_nvenc"); }

struct SizeChoice { const char* label; int w, h; };
const SizeChoice kSizes[] = {
    {QT_TRANSLATE_NOOP("RenderDialog", "Source"), 0, 0},
    {"3840 x 2160 (4K UHD)", 3840, 2160},
    {"2560 x 1440 (QHD)", 2560, 1440},
    {"1920 x 1080 (Full HD)", 1920, 1080},
    {"1280 x 720 (HD)", 1280, 720},
    {"960 x 540", 960, 540},
    {"640 x 360", 640, 360},
    {"1080 x 1920 (vertical)", 1080, 1920},
    {"1080 x 1080 (square)", 1080, 1080},
    {QT_TRANSLATE_NOOP("RenderDialog", "Custom"), -1, -1},
};
struct FpsChoice { const char* label; int num, den; };
const FpsChoice kRates[] = {
    {QT_TRANSLATE_NOOP("RenderDialog", "Source"), 0, 1},
    {"23.976", 24000, 1001}, {"24", 24, 1}, {"25", 25, 1}, {"29.97", 30000, 1001}, {"30", 30, 1},
    {"48", 48, 1}, {"50", 50, 1}, {"59.94", 60000, 1001}, {"60", 60, 1},
};
}  // namespace

// ------------------------------------------------------------------ settings

RenderSettings RenderSettings::load() {
    QSettings st;
    st.beginGroup("render");
    RenderSettings s;
    s.presetId = st.value("preset", s.presetId).toString();
    if (!ExportPresets::find(s.presetId)) s.presetId = "h264";
    s.bitrateMode = st.value("bitrateMode", s.bitrateMode).toBool();
    s.quality = std::clamp(st.value("quality", s.quality).toInt(), 0, 3);
    s.bitrateKbps = std::clamp(st.value("bitrate", s.bitrateKbps).toInt(), 100, 400000);
    s.speed = std::clamp(st.value("speed", s.speed).toInt(), 0, 8);
    s.width = st.value("width", 0).toInt();
    s.height = st.value("height", 0).toInt();
    s.fit = std::clamp(st.value("fit", 0).toInt(), 0, 2);
    s.fps = {st.value("fpsNum", 0).toInt(), st.value("fpsDen", 1).toInt()};
    s.audio = st.value("audio", true).toBool();
    s.audioKbps = st.value("audioKbps", 320).toInt();
    s.sampleRate = st.value("sampleRate", 0).toInt();
    s.bakeGrade = st.value("bakeGrade", true).toBool();
    s.applyLut = st.value("applyLut", true).toBool();
    return s;
}

void RenderSettings::save() const {
    QSettings st;
    st.beginGroup("render");
    st.setValue("preset", presetId);
    st.setValue("bitrateMode", bitrateMode);
    st.setValue("quality", quality);
    st.setValue("bitrate", bitrateKbps);
    st.setValue("speed", speed);
    st.setValue("width", width);
    st.setValue("height", height);
    st.setValue("fit", fit);
    st.setValue("fpsNum", fps.num);
    st.setValue("fpsDen", fps.den);
    st.setValue("audio", audio);
    st.setValue("audioKbps", audioKbps);
    st.setValue("sampleRate", sampleRate);
    st.setValue("bakeGrade", bakeGrade);
    st.setValue("applyLut", applyLut);
}

const ExportPreset* RenderSettings::preset() const { return ExportPresets::find(presetId); }

bool RenderSettings::hasQuality(const ExportPreset* p) {
    const QByteArray c = codecOf(p);
    return c == "libx264" || c == "libx265" || c == "libsvtav1" || c == "libvpx-vp9" || isNvenc(c) || c == "mjpeg";
}
bool RenderSettings::hasBitrate(const ExportPreset* p) {
    const QByteArray c = codecOf(p);
    return c == "libx264" || c == "libx265" || c == "libsvtav1" || c == "libvpx-vp9" || isNvenc(c);
}
bool RenderSettings::hasSpeed(const ExportPreset* p) {
    const QByteArray c = codecOf(p);
    return c == "libx264" || c == "libx265" || c == "libsvtav1" || c == "libvpx-vp9" || isNvenc(c);
}
bool RenderSettings::hasAudioBitrate(const ExportPreset* p) {
    const QByteArray a = p ? QByteArray(p->oac) : QByteArray();
    return a == "aac" || a == "libopus" || a == "libmp3lame";
}

QString RenderSettings::videoOptions() const {
    const ExportPreset* p = preset();
    if (!p) return {};
    const QByteArray c = codecOf(p);
    const bool rate = bitrateMode && hasBitrate(p);
    const QString kb = QString::number(bitrateKbps) + "k";
    const QString maxrate = QString::number(bitrateKbps * 3 / 2) + "k", buf = QString::number(bitrateKbps * 2) + "k";
    QStringList o;
    if (c == "libx264" || c == "libx265") {
        static const int crf264[] = {14, 18, 23, 28}, crf265[] = {16, 20, 26, 30};
        o << QString("preset=%1").arg(kSpeedNames[speed]);
        if (rate) o << "b=" + kb << "maxrate=" + maxrate << "bufsize=" + buf;
        else o << QString("crf=%1").arg(c == "libx264" ? crf264[quality] : crf265[quality]);
        if (c == "libx265") o << "x265-params=log-level=error";
    } else if (isNvenc(c)) {
        static const int cq[] = {16, 20, 25, 31};
        o << QString("preset=p%1").arg(std::clamp(1 + speed * 6 / 8, 1, 7));
        if (rate) o << "rc=vbr" << "b=" + kb << "maxrate=" + maxrate << "bufsize=" + buf;
        else o << "rc=vbr" << QString("cq=%1").arg(cq[quality]) << "b=0";
    } else if (c == "libsvtav1") {
        static const int crf[] = {22, 28, 35, 42};
        o << QString("preset=%1").arg(std::clamp(12 - speed * 10 / 8, 2, 12));
        if (rate) o << "b=" + kb;
        else o << QString("crf=%1").arg(crf[quality]);
    } else if (c == "libvpx-vp9") {
        static const int crf[] = {18, 28, 34, 42};
        o << "row-mt=1" << QString("cpu-used=%1").arg(std::clamp(5 - speed * 5 / 8, 0, 5)) << "deadline=good";
        if (rate) o << "b=" + kb;
        else o << QString("crf=%1").arg(crf[quality]) << "b=0";
    } else if (c == "mjpeg") {
        static const int q[] = {2, 4, 7, 12};
        o << QString("q=%1").arg(q[quality]);
    } else {
        return QString(p->ovcopts);  // the format's own profile sets its quality
    }
    return o.join(',');
}

QString RenderSettings::audioOptions() const {
    const ExportPreset* p = preset();
    if (!p) return {};
    if (hasAudioBitrate(p)) return QString("b=%1k").arg(audioKbps);
    return QString(p->oacopts);
}

QString RenderSettings::summary() const {
    const ExportPreset* p = preset();
    QStringList s;
    s << (p ? QCoreApplication::translate("ExportPresets", p->label) : presetId);
    if (p && hasQuality(p))
        s << (bitrateMode && hasBitrate(p) ? QString("%1 kb/s").arg(bitrateKbps)
                                           : QCoreApplication::translate("RenderDialog", "quality %1").arg(4 - quality));
    s << (width > 0 ? QString("%1x%2").arg(width).arg(height) : QCoreApplication::translate("RenderDialog", "source size"));
    s << (fps.valid() ? QString("%1 fps").arg(fps.value(), 0, 'g', 5) : QCoreApplication::translate("RenderDialog", "source fps"));
    return s.join(", ");
}

// ------------------------------------------------------------------ dialog

QString RenderDialog::suggestion(const RenderSource::Choice& c, const ExportPreset* p) {
    if (!p) return {};
    const QString base = QString("%1_%2").arg(c.name, p->id);
    if (p->sequence()) return QString("%1/%2/%3.").arg(c.dir, base, c.name) + "%04d." + p->ext;  // not arg(): "%04" is a place marker
    return QString("%1/%2.%3").arg(c.dir, base, p->ext);
}

RenderDialog::RenderDialog(const RenderSource& src, QWidget* parent) : QDialog(parent), src_(src) {
    setWindowTitle(tr("Render Video"));
    setObjectName("renderVideo");
    setMinimumWidth(600);
    const RenderSettings s = RenderSettings::load();
    auto* v = new QVBoxLayout(this);

    // What to render
    auto* whatRow = new QHBoxLayout;
    what_ = new QButtonGroup(this);
    const char* names[] = {QT_TR_NOOP("Render In and Out"), QT_TR_NOOP("Render Selected"), QT_TR_NOOP("Render Shelf")};
    const char* tips[] = {QT_TR_NOOP("The playing clip between its in and out points (I / O)"),
                          QT_TR_NOOP("The clips selected on the shelf, one after the other"),
                          QT_TR_NOOP("Every clip on the shelf, one after the other")};
    int first = -1;
    for (int i = 0; i < 3; ++i) {
        auto* b = new QRadioButton(tr(names[i]), this);
        b->setToolTip(tr(tips[i]));
        b->setEnabled(src.choice[i].enabled);
        what_->addButton(b, i);
        whatRow->addWidget(b);
        if (src.choice[i].enabled && first < 0) first = i;
    }
    whatRow->addStretch(1);
    const int start = src.choice[src.initial].enabled ? src.initial : std::max(0, first);
    what_->button(start)->setChecked(true);
    v->addLayout(whatRow);
    whatNote_ = new QLabel(this);
    whatNote_->setWordWrap(true);
    whatNote_->setObjectName("renderSummary");
    whatNote_->setStyleSheet("color: rgb(170,170,170);");
    v->addWidget(whatNote_);

    // Format and file
    auto* top = new QFormLayout;
    format_ = new QComboBox(this);
    auto* model = qobject_cast<QStandardItemModel*>(format_->model());
    QString group;
    for (const auto& p : ExportPresets::all()) {
        if (group != p.group) {
            group = p.group;
            format_->addItem(tr("— %1 —").arg(QCoreApplication::translate("ExportPresets", p.group)));
            model->item(format_->count() - 1)->setEnabled(false);
        }
        format_->addItem(QCoreApplication::translate("ExportPresets", p.label), QString(p.id));
    }
    const int fi = format_->findData(s.presetId);
    format_->setCurrentIndex(fi >= 0 ? fi : format_->findData("h264"));
    top->addRow(tr("Format and codec"), format_);
    auto* pathRow = new QHBoxLayout;
    path_ = new QLineEdit(this);
    auto* browse = new QPushButton(tr("Browse..."), this);
    pathRow->addWidget(path_, 1);
    pathRow->addWidget(browse);
    top->addRow(tr("Save to"), pathRow);
    v->addLayout(top);

    // Video
    auto* vbox = new QGroupBox(tr("Video"), this);
    auto* vf = new QFormLayout(vbox);
    rate_ = new QComboBox(this);
    rate_->addItem(tr("Constant quality"));
    rate_->addItem(tr("Target bitrate"));
    rate_->setCurrentIndex(s.bitrateMode ? 1 : 0);
    vf->addRow(tr("Rate control"), rate_);
    quality_ = new QComboBox(this);
    quality_->addItems({tr("Best"), tr("High"), tr("Medium"), tr("Low (small file)")});
    quality_->setCurrentIndex(s.quality);
    vf->addRow(tr("Quality"), quality_);
    bitrate_ = new QSpinBox(this);
    bitrate_->setRange(100, 400000);
    bitrate_->setSingleStep(500);
    bitrate_->setSuffix(" kb/s");
    bitrate_->setValue(s.bitrateKbps);
    vf->addRow(tr("Bitrate"), bitrate_);
    speed_ = new QComboBox(this);
    speed_->addItems({tr("Fastest"), tr("Faster"), tr("Very fast"), tr("Fast"), tr("Somewhat fast"), tr("Medium"), tr("Slow"),
                      tr("Slower"), tr("Slowest (smallest file)")});
    speed_->setCurrentIndex(s.speed);
    vf->addRow(tr("Encoder speed"), speed_);
    auto* sizeRow = new QHBoxLayout;
    size_ = new QComboBox(this);
    int sizeIdx = int(std::size(kSizes)) - 1;
    for (int i = 0; i < int(std::size(kSizes)); ++i) {
        QString label = kSizes[i].w <= 0 ? tr(kSizes[i].label) : QString(kSizes[i].label);
        if (kSizes[i].w == 0 && !src.size.isEmpty()) label += QString(" (%1 x %2)").arg(src.size.width()).arg(src.size.height());
        size_->addItem(label);
        if (kSizes[i].w == s.width && kSizes[i].h == s.height) sizeIdx = i;
    }
    if (s.width == 0) sizeIdx = 0;
    size_->setCurrentIndex(sizeIdx);
    w_ = new QSpinBox(this);
    h_ = new QSpinBox(this);
    for (QSpinBox* b : {w_, h_}) {
        b->setRange(16, 8192);
        b->setSingleStep(2);
    }
    w_->setValue(s.width > 0 ? s.width : (src.size.width() > 0 ? src.size.width() : 1920));
    h_->setValue(s.height > 0 ? s.height : (src.size.height() > 0 ? src.size.height() : 1080));
    x_ = new QLabel("x", this);
    sizeRow->addWidget(size_, 1);
    sizeRow->addWidget(w_);
    sizeRow->addWidget(x_);
    sizeRow->addWidget(h_);
    vf->addRow(tr("Resolution"), sizeRow);
    fit_ = new QComboBox(this);
    fit_->addItems({tr("Fit (black bars)"), tr("Fill (crop the edges)"), tr("Stretch")});
    fit_->setCurrentIndex(s.fit);
    vf->addRow(tr("Shape"), fit_);
    fps_ = new QComboBox(this);
    int fpsIdx = 0;
    for (int i = 0; i < int(std::size(kRates)); ++i) {
        fps_->addItem(i == 0 ? tr(kRates[i].label) : QString(kRates[i].label));
        if (s.fps.valid() && kRates[i].num == s.fps.num && kRates[i].den == s.fps.den) fpsIdx = i;
    }
    fps_->setCurrentIndex(fpsIdx);
    vf->addRow(tr("Frame rate"), fps_);
    startNum_ = new QSpinBox(this);
    startNum_->setRange(0, 9999999);
    startNum_->setValue(src.clipIsSequence ? src.firstFrame : 1001);
    vf->addRow(tr("First frame number"), startNum_);
    v->addWidget(vbox);

    // Audio
    auto* abox = new QGroupBox(tr("Audio"), this);
    auto* af = new QFormLayout(abox);
    audio_ = new QCheckBox(tr("Include sound"), this);
    audio_->setChecked(s.audio);
    af->addRow(audio_);
    abitrate_ = new QComboBox(this);
    for (int k : {96, 128, 160, 192, 256, 320}) abitrate_->addItem(QString("%1 kb/s").arg(k), k);
    abitrate_->setCurrentIndex(std::max(0, abitrate_->findData(s.audioKbps)));
    af->addRow(tr("Audio bitrate"), abitrate_);
    srate_ = new QComboBox(this);
    srate_->addItem(tr("Format's own"), 0);
    srate_->addItem("44.1 kHz", 44100);
    srate_->addItem("48 kHz", 48000);
    srate_->addItem("96 kHz", 96000);
    srate_->setCurrentIndex(std::max(0, srate_->findData(s.sampleRate)));
    af->addRow(tr("Sample rate"), srate_);
    v->addWidget(abox);

    // Colour and subtitles
    auto* cbox = new QGroupBox(tr("Colour and subtitles"), this);
    auto* cf = new QVBoxLayout(cbox);
    grade_ = new QCheckBox(tr("Bake each clip's colour grade"), this);
    grade_->setChecked(s.bakeGrade);
    lut_ = new QCheckBox(src.colourKind == 1   ? tr("Apply the LUT: %1").arg(src.colourName)
                         : src.colourKind == 2 ? tr("Apply the colour view: %1").arg(src.colourName)
                                               : tr("Apply the LUT / colour view (none is on)"),
                         this);
    lut_->setChecked(s.applyLut && src.colourKind != 0);
    lut_->setEnabled(src.colourKind != 0);
    subs_ = new QCheckBox(tr("Burn in subtitles (with the current subtitle style)"), this);
    subs_->setChecked(false);
    cf->addWidget(grade_);
    cf->addWidget(lut_);
    cf->addWidget(subs_);
    v->addWidget(cbox);

    note_ = new QLabel(this);
    note_->setWordWrap(true);
    v->addWidget(note_);

    auto* buttons = new QDialogButtonBox(this);
    buttons->addButton(tr("Render"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        settings().save();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(buttons);

    connect(browse, &QPushButton::clicked, this, [this] {
        const ExportPreset* p = ExportPresets::find(format_->currentData().toString());
        if (!p) return;
        if (p->sequence()) {
            const QString d = QFileDialog::getExistingDirectory(this, tr("Folder for the frames"), QFileInfo(path_->text()).absolutePath());
            if (!d.isEmpty()) path_->setText(QDir::toNativeSeparators(d + "/" + QFileInfo(path_->text()).fileName()));
        } else {
            const QString f = QFileDialog::getSaveFileName(this, tr("Render Video"), path_->text(), QString("*.%1").arg(p->ext));
            if (!f.isEmpty()) path_->setText(QDir::toNativeSeparators(f));
        }
    });
    connect(what_, &QButtonGroup::idClicked, this, [this] {
        sync();
        updateOutput();
    });
    connect(format_, &QComboBox::currentIndexChanged, this, [this] {
        const ExportPreset* p = ExportPresets::find(format_->currentData().toString());
        // Keep raw values by default when the result is OpenEXR (scene-linear stays linear).
        if (p && lut_->isEnabled()) lut_->setChecked(QByteArray(p->ext) != "exr");
        sync();
        updateOutput();
    });
    for (QComboBox* c : {rate_, size_, quality_}) connect(c, &QComboBox::currentIndexChanged, this, [this] { sync(); });
    connect(audio_, &QCheckBox::toggled, this, [this] { sync(); });
    connect(grade_, &QCheckBox::toggled, this, [this] { sync(); });
    sync();
    updateOutput();
}

void RenderDialog::sync() {
    const int w = what_->checkedId();
    whatNote_->setText(src_.choice[std::max(0, w)].summary);
    // Several clips in one movie: only the movie formats.
    auto* model = qobject_cast<QStandardItemModel*>(format_->model());
    for (int i = 0; i < format_->count(); ++i) {
        const ExportPreset* p = ExportPresets::find(format_->itemData(i).toString());
        if (!p) continue;
        bool ok = w == InOut || (!p->sequence() && !p->audioOnly());
        if (w == InOut && src_.clipIsSequence && p->audioOnly()) ok = false;  // a sequence has no sound
        model->item(i)->setEnabled(ok);
    }
    const ExportPreset* p = ExportPresets::find(format_->currentData().toString());
    if (p && !model->item(format_->currentIndex())->isEnabled()) {
        format_->setCurrentIndex(format_->findData("h264"));
        return;  // called again by the change
    }
    const bool video = p && *p->ovc;
    const bool q = RenderSettings::hasQuality(p), b = RenderSettings::hasBitrate(p);
    rate_->setEnabled(b);
    const bool byRate = b && rate_->currentIndex() == 1;
    quality_->setEnabled(q && !byRate);
    bitrate_->setEnabled(byRate);
    speed_->setEnabled(RenderSettings::hasSpeed(p));
    size_->setEnabled(video);
    const bool custom = kSizes[size_->currentIndex()].w < 0;
    w_->setVisible(custom);
    h_->setVisible(custom);
    x_->setVisible(custom);
    fit_->setEnabled(video && size_->currentIndex() != 0);
    fps_->setEnabled(video && p && !p->sequence());
    startNum_->setEnabled(p && p->sequence());
    const bool hasAudio = p && *p->oac && !(w == InOut && (src_.clipIsSequence || !src_.clipHasAudio));
    audio_->setEnabled(hasAudio);
    abitrate_->setEnabled(hasAudio && audio_->isChecked() && RenderSettings::hasAudioBitrate(p));
    srate_->setEnabled(hasAudio && audio_->isChecked());
    grade_->setEnabled(video);
    subs_->setEnabled(w == InOut && video && src_.canBurnSubtitles);
    // A sequence's grade sits on its colour view: baking the grade needs the view baked too.
    if (w == InOut && src_.clipIsSequence && grade_->isChecked() && src_.colourKind != 0) {
        lut_->setChecked(true);
        lut_->setEnabled(false);
    } else {
        lut_->setEnabled(video && src_.colourKind != 0);
    }
    QStringList notes;
    if (p && video && !q) notes << tr("This format's quality is set by its profile.");
    if (p && QByteArray(p->ovc).endsWith("_nvenc")) notes << tr("Needs an NVIDIA graphics card.");
    if (p && p->sequence()) notes << tr("Frames are written as name.####.ext, starting at the first frame number.");
    if (w != InOut) notes << tr("Every clip is scaled to one picture size and frame rate, so the result plays as one movie.");
    note_->setText(notes.join(' '));
}

// Suggest a name for the choice and format; keep a name the user typed (with the new extension).
void RenderDialog::updateOutput() {
    const ExportPreset* p = ExportPresets::find(format_->currentData().toString());
    if (!p) return;
    const QString suggestion = QDir::toNativeSeparators(RenderDialog::suggestion(src_.choice[std::max(0, what_->checkedId())], p));
    if (path_->text().isEmpty() || path_->text() == lastAuto_) {
        path_->setText(suggestion);
    } else {
        QString t = path_->text();
        const int dot = t.lastIndexOf('.');
        if (dot > t.lastIndexOf(QDir::separator())) t = t.left(dot);
        if (p->sequence() && !t.contains("%")) t += ".%04d";
        if (!p->sequence()) t.remove(QRegularExpression("\\.%0\\dd$"));
        path_->setText(t + "." + p->ext);
    }
    lastAuto_ = suggestion;
}

RenderDialog::What RenderDialog::what() const { return What(std::max(0, what_->checkedId())); }

RenderSettings RenderDialog::settings() const {
    RenderSettings s;
    s.presetId = format_->currentData().toString();
    s.bitrateMode = rate_->currentIndex() == 1;
    s.quality = quality_->currentIndex();
    s.bitrateKbps = bitrate_->value();
    s.speed = speed_->currentIndex();
    const SizeChoice& sc = kSizes[size_->currentIndex()];
    if (sc.w < 0) {
        s.width = w_->value() & ~1;   // even: 4:2:0 needs it
        s.height = h_->value() & ~1;
    } else {
        s.width = sc.w;
        s.height = sc.h;
    }
    s.fit = fit_->currentIndex();
    const FpsChoice& fc = kRates[fps_->currentIndex()];
    s.fps = {fc.num, fc.den};
    s.audio = audio_->isEnabled() ? audio_->isChecked() : audio_->isChecked();
    s.audioKbps = abitrate_->currentData().toInt();
    s.sampleRate = srate_->currentData().toInt();
    s.bakeGrade = grade_->isChecked();
    s.applyLut = lut_->isChecked();
    return s;
}

QString RenderDialog::output() const { return QDir::fromNativeSeparators(path_->text()); }
bool RenderDialog::burnSubtitles() const { return subs_->isEnabled() && subs_->isChecked(); }
int RenderDialog::startNumber() const { return startNum_->value(); }
