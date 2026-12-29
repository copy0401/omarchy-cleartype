#include "backend.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <sys/stat.h>
#include <unistd.h>

namespace {

QString stripQuotes(QString value) {
    value = value.trimmed();
    if (value.size() >= 2 && value.startsWith('\'') && value.endsWith('\''))
        value = value.mid(1, value.size() - 2);
    return value;
}

QString readText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

// Atomic write so a half-written config never replaces a good one.
bool writeText(const QString &path, const QString &text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray bytes = text.toUtf8();
    if (file.write(bytes) != bytes.size())
        return false;
    return file.commit();
}

// Value of `key = value` (or `key=value`) on its own line.
QString lineValue(const QString &text, const QString &key) {
    const QRegularExpression re(QStringLiteral("^\\s*%1\\s*[=:]\\s*(.+?)\\s*$").arg(QRegularExpression::escape(key)),
                                QRegularExpression::MultilineOption);
    const auto match = re.match(text);
    return match.hasMatch() ? stripQuotes(match.captured(1)) : QString();
}

QString hintToConst(const QString &value) {
    if (value == "none") return "hintnone";
    if (value == "slight") return "hintslight";
    if (value == "medium") return "hintmedium";
    return "hintfull";
}

QString constToHint(const QString &value) {
    const QString v = value.trimmed().toLower();
    if (v == "hintnone" || v == "0") return "none";
    if (v == "hintslight" || v == "1") return "slight";
    if (v == "hintmedium" || v == "2") return "medium";
    return "full";
}

QString lcdToConst(const QString &value) {
    if (value == "light") return "lcdlight";
    if (value == "legacy") return "lcdlegacy";
    if (value == "none") return "lcdnone";
    return "lcddefault";
}

QString constToLcd(const QString &value) {
    const QString v = value.trimmed().toLower();
    if (v == "lcdlight" || v == "2") return "light";
    if (v == "lcdlegacy" || v == "3") return "legacy";
    if (v == "lcdnone" || v == "0") return "none";
    return "default";
}

// Reads a `<const>...</const>` following an `<edit name="...">`.
QString constValue(const QString &xml, const QString &name) {
    const QRegularExpression re(QStringLiteral("name=\"%1\"[^>]*>\\s*<const>([^<]+)</const>").arg(name));
    const auto match = re.match(xml);
    return match.hasMatch() ? match.captured(1).trimmed() : QString();
}

QString xmlEscape(QString value) {
    value.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;").replace('"', "&quot;");
    return value;
}

// mkdtemp creates the directory atomically with mode 0700. Check the result
// with lstat as well so cleanup can never touch a directory we do not own or
// one another user can read or write.
bool isPrivateOwnedDirectory(const QString &path) {
    if (path.isEmpty())
        return false;
    struct stat st {};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return false;
    return S_ISDIR(st.st_mode) && st.st_uid == ::geteuid() && (st.st_mode & 0077) == 0;
}

} // namespace

Backend::Backend(const QString &home, const QString &backupRoot, const QString &gsettings, const QString &pangoView,
                 const QString &fcMatch, const QString &fcList, QObject *parent, int renderTimeoutMs)
    : QObject(parent),
      m_home(home.isEmpty() ? QDir::homePath() : home),
      m_backupRoot(backupRoot.isEmpty() ? m_home + "/Work/font-setting-backups" : backupRoot),
      m_gsettings(gsettings.isEmpty() ? QStringLiteral("gsettings") : gsettings),
      m_pangoView(pangoView.isEmpty() ? QStringLiteral("pango-view") : pangoView),
      m_fcMatch(fcMatch.isEmpty() ? QStringLiteral("fc-match") : fcMatch),
      m_fcList(fcList.isEmpty() ? QStringLiteral("fc-list") : fcList) {
    // A fresh, unguessable, 0700 directory per instance; never a fixed name
    // under the shared temp directory.
    m_previewDir = std::make_unique<QTemporaryDir>(QDir::tempPath() + "/omarchy-cleartype-XXXXXX");
    if (!m_previewDir->isValid() || !isPrivateOwnedDirectory(m_previewDir->path()))
        m_previewDir.reset();
    m_previewFailed = !m_previewDir;

    m_renderDebounce.setSingleShot(true);
    m_renderDebounce.setInterval(150);
    connect(&m_renderDebounce, &QTimer::timeout, this, &Backend::startPreviews);
    connect(&m_renderProcess, &QProcess::finished, this,
            [this](int exitCode, QProcess::ExitStatus status) { onRenderFinished(exitCode, status); });
    connect(&m_renderProcess, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_renderingGeneration != m_renderGeneration || !m_renderPending)
            return;
        m_renderTimeout.stop();
        m_previewFailed = true;
        ++m_renderIndex;
        renderNext();
    });
    m_renderTimeout.setSingleShot(true);
    m_renderTimeout.setInterval(renderTimeoutMs > 0 ? renderTimeoutMs : 10000);
    connect(&m_renderTimeout, &QTimer::timeout, this, [this] {
        if (m_renderProcess.state() == QProcess::NotRunning || !m_renderPending)
            return;
        // A stalled renderer must not hold the app or its temp files forever.
        m_renderTimedOut = true;
        m_previewFailed = true;
        m_renderProcess.kill();
    });
    readFonts();
    readState();
}

Backend::~Backend() {
    m_renderDebounce.stop();
    m_renderTimeout.stop();
    m_renderProcess.disconnect();
    if (m_renderProcess.state() != QProcess::NotRunning) {
        m_renderProcess.kill();
        m_renderProcess.waitForFinished(1000);
    }
    m_previewDir.reset();
}

bool Backend::run(const QString &program, const QStringList &arguments, QString *output) const {
    QProcess process;
    process.start(program, arguments);
    if (!process.waitForStarted(3000))
        return false;
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished(1000);
        return false;
    }
    if (output)
        *output = QString::fromUtf8(process.readAllStandardOutput()).trimmed();
    return process.exitCode() == 0;
}

QString Backend::gsettingsGet(const QString &key) const {
    QString out;
    return run(m_gsettings, {"get", "org.gnome.desktop.interface", key}, &out) ? stripQuotes(out) : QString();
}

bool Backend::gsettingsSet(const QString &key, const QString &value) const {
    return run(m_gsettings, {"set", "org.gnome.desktop.interface", key, value}, nullptr);
}

void Backend::readFonts() {
    QStringList result;
    QString out;
    // Same set as `omarchy font list`: monospace fonts, including dual-width
    // (spacing=90) ones, without emoji/icon fonts. Every alias a font reports
    // is kept, so a config naming either the canonical or the alias family
    // (青玄明體 Mono TC Nerd vs GreenMystery Mono TC Nerd Font) matches the list.
    auto addFamilies = [&result](const QString &output) {
        for (const auto &line : output.split('\n', Qt::SkipEmptyParts)) {
            for (const auto &alias : line.split(',', Qt::SkipEmptyParts)) {
                const QString name = alias.trimmed();
                if (!name.isEmpty() && !result.contains(name))
                    result << name;
            }
        }
    };
    if (run(m_fcList, {":spacing=100", "-f", "%{family}\n"}, &out))
        addFamilies(out);
    if (run(m_fcList, {":spacing=90", "-f", "%{family}\n"}, &out))
        addFamilies(out);
    result.removeIf([](const QString &name) {
        static const QRegularExpression skip("emoji|signwriting|^omarchy$", QRegularExpression::CaseInsensitiveOption);
        return skip.match(name).hasMatch();
    });
    result.sort(Qt::CaseInsensitive);
    if (result != m_fonts) {
        m_fonts = result;
        emit fontsChanged();
    }
}

void Backend::readState() {
    Values v;

    QString out;
    if (run(m_fcMatch, {"monospace", "-f", "%{family[0]}\n"}, &out) && !out.isEmpty())
        v.systemFont = out.split('\n').first().trimmed();
    if (v.systemFont.isEmpty())
        v.systemFont = QStringLiteral("monospace");

    // Terminal: the user's terminal config is the source of truth.
    const QString foot = readText(footPath());
    const auto footFont = QRegularExpression(QStringLiteral("^font=([^:\\n]+):size=([0-9.]+)"),
                                             QRegularExpression::MultilineOption)
                              .match(foot);
    if (footFont.hasMatch()) {
        v.terminalFont = footFont.captured(1).trimmed();
        v.terminalFontSize = qRound(footFont.captured(2).toDouble());
    } else {
        v.terminalFont = v.systemFont;
    }

    // Shell text size, GTK scaling and interface font point size.
    const QString shell = readText(shellTomlPath());
    const auto baseSize = QRegularExpression(QStringLiteral("^\\s*base-size\\s*=\\s*(\\d+)"),
                                             QRegularExpression::MultilineOption)
                              .match(shell);
    if (baseSize.hasMatch())
        v.textSize = baseSize.captured(1).toInt();

    // The scaling factor is derived from the text size and GTK font point
    // size using omarchy-display-text-size's formula, not edited by hand. The
    // value currently in gsettings is kept only to notice when the system has
    // drifted away from the formula.
    const QString scaling = gsettingsGet("text-scaling-factor");
    if (!scaling.isEmpty())
        m_systemGtkScaling = scaling.toDouble();
    const QString fontName = gsettingsGet("font-name");
    if (!fontName.isEmpty()) {
        const auto pt = QRegularExpression(QStringLiteral("(\\d+(?:\\.\\d+)?)\\s*$")).match(fontName);
        if (pt.hasMatch())
            v.gtkFontPt = qRound(pt.captured(1).toDouble());
    }
    v.gtkScaling = gtkScalingFor(v.textSize, v.gtkFontPt);

    // Rendering: gsettings holds what GTK uses; the fontconfig file holds what
    // the rest of the desktop uses. Read the controlled values from gsettings,
    // and the LCD filter (GTK has no key for it) from fonts.conf.
    const QString hinting = gsettingsGet("font-hinting");
    if (!hinting.isEmpty())
        v.hinting = hinting;
    const QString antialiasing = gsettingsGet("font-antialiasing");
    if (!antialiasing.isEmpty())
        v.antialiasing = antialiasing;
    const QString rgba = gsettingsGet("font-rgba-order");
    if (!rgba.isEmpty())
        v.rgbaOrder = rgba;

    const QString fontsConf = readText(fontconfigPath());
    if (!fontsConf.isEmpty()) {
        const QString lcd = constValue(fontsConf, "lcdfilter");
        if (!lcd.isEmpty())
            v.lcdFilter = constToLcd(lcd);
        if (hinting.isEmpty()) {
            const QString hs = constValue(fontsConf, "hintstyle");
            if (!hs.isEmpty())
                v.hinting = constToHint(hs);
        }
        if (antialiasing.isEmpty() || rgba.isEmpty()) {
            const QString rgbaConst = constValue(fontsConf, "rgba");
            if (rgba.isEmpty() && !rgbaConst.isEmpty() && rgbaConst != "none")
                v.rgbaOrder = rgbaConst;
        }
    }

    m_loaded = v;
    adopt(v);
    emit settingsChanged();
    schedulePreviews();
}

Backend::Values Backend::current() const {
    Values v;
    v.systemFont = m_systemFont;
    v.terminalFont = m_terminalFont;
    v.textSize = m_textSize;
    v.gtkScaling = m_gtkScaling;
    v.gtkFontPt = m_gtkFontPt;
    v.terminalFontSize = m_terminalFontSize;
    v.hinting = m_hinting;
    v.antialiasing = m_antialiasing;
    v.rgbaOrder = m_rgbaOrder;
    v.lcdFilter = m_lcdFilter;
    return v;
}

void Backend::adopt(const Values &v) {
    m_systemFont = v.systemFont;
    m_terminalFont = v.terminalFont;
    m_textSize = v.textSize;
    m_gtkScaling = v.gtkScaling;
    m_gtkFontPt = v.gtkFontPt;
    m_terminalFontSize = v.terminalFontSize;
    m_hinting = v.hinting;
    m_antialiasing = v.antialiasing;
    m_rgbaOrder = v.rgbaOrder;
    m_lcdFilter = v.lcdFilter;
}

void Backend::load() {
    readFonts();
    readState();
}

void Backend::revert() {
    adopt(m_loaded);
    emit settingsChanged();
    schedulePreviews();
}

bool Backend::dirty() const {
    return !(current() == m_loaded) || qAbs(m_systemGtkScaling - m_gtkScaling) > 0.00005;
}

QVariantList Backend::hintingPreviews() const {
    QVariantList rows;
    for (const QString &style : {QStringLiteral("none"), QStringLiteral("slight"), QStringLiteral("medium"),
                                 QStringLiteral("full")}) {
        QVariantMap row;
        row["style"] = style;
        row["path"] = m_previewFiles.value(style);
        row["failed"] = m_previewFailed;
        rows << row;
    }
    return rows;
}

void Backend::setSystemFont(const QString &value) {
    if (m_systemFont == value) return;
    m_systemFont = value;
    emit settingsChanged();
    schedulePreviews();
}
void Backend::setTerminalFont(const QString &value) {
    if (m_terminalFont == value) return;
    m_terminalFont = value;
    emit settingsChanged();
}
void Backend::setTextSize(int value) {
    if (m_textSize == value) return;
    m_textSize = value;
    m_gtkScaling = gtkScalingFor(m_textSize, m_gtkFontPt);
    emit settingsChanged();
    schedulePreviews();
}
void Backend::setGtkFontPt(int value) {
    if (m_gtkFontPt == value) return;
    m_gtkFontPt = value;
    m_gtkScaling = gtkScalingFor(m_textSize, m_gtkFontPt);
    emit settingsChanged();
}
void Backend::setTerminalFontSize(int value) {
    if (m_terminalFontSize == value) return;
    m_terminalFontSize = value;
    emit settingsChanged();
}
void Backend::setHinting(const QString &value) {
    if (m_hinting == value) return;
    m_hinting = value;
    emit settingsChanged();
    schedulePreviews();
}
void Backend::setAntialiasing(const QString &value) {
    if (m_antialiasing == value) return;
    m_antialiasing = value;
    emit settingsChanged();
    schedulePreviews();
}
void Backend::setRgbaOrder(const QString &value) {
    if (m_rgbaOrder == value) return;
    m_rgbaOrder = value;
    emit settingsChanged();
    schedulePreviews();
}
void Backend::setLcdFilter(const QString &value) {
    if (m_lcdFilter == value) return;
    m_lcdFilter = value;
    emit settingsChanged();
    schedulePreviews();
}

void Backend::setPreviewColors(const QVariant &background, const QVariant &foreground) {
    const QString bg = background.toString();
    const QString fg = foreground.toString();
    if (bg == m_previewBackground && fg == m_previewForeground)
        return;
    if (!bg.isEmpty())
        m_previewBackground = bg;
    if (!fg.isEmpty())
        m_previewForeground = fg;
    schedulePreviews();
}

// ----- previews -----

void Backend::schedulePreviews() {
    m_renderDebounce.start();
}

QString Backend::previewConfig(const QString &style) const {
    const QString rgba = m_antialiasing == "rgba" ? m_rgbaOrder : QStringLiteral("none");
    const QString antialias = m_antialiasing == "none" ? "false" : "true";
    const QString lcd = m_antialiasing == "rgba" ? lcdToConst(m_lcdFilter) : QStringLiteral("lcdnone");
    return QStringLiteral(
               "<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n<fontconfig>\n"
               "  <include ignore_missing=\"yes\">/etc/fonts/fonts.conf</include>\n"
               "  <match target=\"font\">\n"
               "    <edit name=\"antialias\" mode=\"assign\" binding=\"strong\"><bool>%1</bool></edit>\n"
               "    <edit name=\"hinting\" mode=\"assign\" binding=\"strong\"><bool>true</bool></edit>\n"
               "    <edit name=\"hintstyle\" mode=\"assign\" binding=\"strong\"><const>%2</const></edit>\n"
               "    <edit name=\"rgba\" mode=\"assign\" binding=\"strong\"><const>%3</const></edit>\n"
               "    <edit name=\"lcdfilter\" mode=\"assign\" binding=\"strong\"><const>%4</const></edit>\n"
               "  </match>\n</fontconfig>\n")
        .arg(antialias, hintToConst(style), rgba, lcd);
}

void Backend::startPreviews() {
    ++m_renderGeneration;
    m_previewFailed = !m_previewDir;
    if (!m_previewDir) {
        m_renderPending = false;
        emit previewsChanged();
        return;
    }

    // Keep only the current generation: wipe files left by earlier renders
    // before starting the new one.
    QDir previewOutput(m_previewDir->path());
    for (const QFileInfo &entry : previewOutput.entryInfoList(QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot))
        QFile::remove(entry.absoluteFilePath());

    m_renderIndex = 0;
    m_renderPending = true;
    if (m_renderProcess.state() != QProcess::NotRunning) {
        // The stale finished handler picks up the new generation.
        m_renderProcess.kill();
        return;
    }
    renderNext();
}

void Backend::renderNext() {
    static const QStringList styles{"none", "slight", "medium", "full"};
    if (!m_renderPending || m_renderIndex >= styles.size()) {
        m_renderPending = false;
        emit previewsChanged();
        return;
    }
    if (!m_previewDir) {
        m_renderPending = false;
        m_previewFailed = true;
        emit previewsChanged();
        return;
    }
    if (m_renderProcess.state() != QProcess::NotRunning)
        return; // finished handler calls us again

    const QString style = styles.at(m_renderIndex);
    const QString config = m_previewDir->path() + "/fc-" + style + ".conf";
    writeText(config, previewConfig(style));

    const QString output = m_previewDir->path() + "/hint-" + style + "-" + QString::number(m_renderGeneration) + ".png";
    QFile::remove(output);
    m_previewFiles.insert(style, output);

    const QString text = QStringLiteral(
        "Hinting: %1\n"
        "abcdefghijklmnopqrstuvwxyz \n"
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ\n"
        "燈齪齜貓躍過龜磚牆莔，\n"
        "灯龊龇猫跃过龟砖墙晧。\n"
        "0123456789 0Oо 1lI \n"
        "!= <=  === fi fl ff ffi ffl\n"
        "😀❤️\uE0B0 \uE0B1 \uE0B2 \uE0B3 \uE0B8 \uE0BA\uE73C \uE749 \uE625 \uE795 \uF418 \uF113 \uEA83")
                             .arg(style);

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("FONTCONFIG_FILE", config);
    m_renderProcess.setProcessEnvironment(env);
    m_renderingGeneration = m_renderGeneration;
    m_renderingStyle = style;
    m_renderTimedOut = false;
    m_renderTimeout.start();
    m_renderProcess.start(m_pangoView, {"-q", "--no-display", "--font", m_systemFont + " " + QString::number(m_textSize),
                                        "--pixels", "--dpi=93", "--margin=20",
                                        "--background=" + m_previewBackground,
                                        "--foreground=" + m_previewForeground, "--text=" + text,
                                        "--output=" + output});
}

void Backend::onRenderFinished(int exitCode, QProcess::ExitStatus status) {
    m_renderTimeout.stop();
    if (m_renderingGeneration != m_renderGeneration || !m_renderPending) {
        if (m_renderPending)
            renderNext();
        return;
    }
    const bool ok = !m_renderTimedOut && exitCode == 0 && status == QProcess::NormalExit
                    && QFileInfo::exists(m_previewFiles.value(m_renderingStyle));
    if (!ok)
        m_previewFailed = true;
    ++m_renderIndex;
    renderNext();
}

// ----- writing -----

double Backend::gtkScalingFor(int textSize, int gtkFontPt) {
    if (gtkFontPt <= 0)
        return 1.0;
    // Same arithmetic as omarchy-display-text-size:
    //   factor = round(gtk_pt * px / 12) / gtk_pt
    const int whole = qRound(gtkFontPt * textSize / 12.0);
    return double(whole) / double(gtkFontPt);
}

QString Backend::renderFontsConf(const Values &v) {
    const QString family = xmlEscape(v.systemFont);
    const bool antialias = v.antialiasing != "none";
    const bool rgbaOn = v.antialiasing == "rgba";
    const QString rgba = rgbaOn ? v.rgbaOrder : QStringLiteral("none");
    // The LCD filter only affects subpixel rendering, but keep writing the
    // user's choice so it survives a round trip through the file unchanged
    // and is already set when they switch back to rgba.
    const QString lcd = lcdToConst(v.lcdFilter);
    const QString hintstyle = hintToConst(v.hinting);

    auto mapping = [&family](const QString &generic) {
        return QStringLiteral("  <match target=\"pattern\">\n"
                              "    <test name=\"family\" qual=\"any\">\n"
                              "      <string>%1</string>\n"
                              "    </test>\n"
                              "    <edit name=\"family\" mode=\"prepend_first\" binding=\"strong\">\n"
                              "      <string>%2</string>\n"
                              "    </edit>\n"
                              "  </match>\n")
            .arg(generic, family);
    };

    QString xml = QStringLiteral("<?xml version=\"1.0\"?>\n<!DOCTYPE fontconfig SYSTEM \"fonts.dtd\">\n"
                                 "<fontconfig>\n"
                                 "  <!-- Managed by Omarchy ClearType -->\n");
    for (const QString &generic : {QStringLiteral("monospace"), QStringLiteral("sans-serif"),
                                   QStringLiteral("serif"), QStringLiteral("system-ui"),
                                   QStringLiteral("Liberation Sans"), QStringLiteral("Liberation Serif")})
        xml += mapping(generic);

    xml += QStringLiteral("  <match target=\"font\">\n"
                          "    <edit name=\"antialias\" mode=\"assign\"><bool>%1</bool></edit>\n"
                          "    <edit name=\"hinting\" mode=\"assign\"><bool>true</bool></edit>\n"
                          "    <edit name=\"hintstyle\" mode=\"assign\"><const>%2</const></edit>\n"
                          "    <edit name=\"rgba\" mode=\"assign\"><const>%3</const></edit>\n"
                          "    <edit name=\"lcdfilter\" mode=\"assign\"><const>%4</const></edit>\n"
                          "  </match>\n")
             .arg(antialias ? "true" : "false", hintstyle, rgba, lcd);

    // Dual-width fonts report spacing=90 natively; omarchy's shell expects the
    // chosen monospace family to report 100 so it is treated as monospace.
    xml += QStringLiteral("  <match target=\"font\">\n"
                          "    <test name=\"family\" compare=\"contains\">\n"
                          "      <string>%1</string>\n"
                          "    </test>\n"
                          "    <edit name=\"spacing\" mode=\"assign\" binding=\"strong\">\n"
                          "      <int>100</int>\n"
                          "    </edit>\n"
                          "  </match>\n")
               .arg(family);
    xml += "</fontconfig>\n";
    return xml;
}

bool Backend::writeFontsConf(const Values &v) const {
    return writeText(fontconfigPath(), renderFontsConf(v));
}

bool Backend::writeTerminal(const QString &path, const Values &v, const QString &kind) const {
    if (!QFileInfo::exists(path))
        return true;
    QString text = readText(path);
    const QString family = v.terminalFont;
    const QString size = QString::number(v.terminalFontSize);

    if (kind == "foot") {
        if (text.contains(QRegularExpression(QStringLiteral("^font="), QRegularExpression::MultilineOption))) {
            text.replace(QRegularExpression(QStringLiteral("^font=.*$"), QRegularExpression::MultilineOption),
                         "font=" + family + ":size=" + size);
        } else {
            text += "\nfont=" + family + ":size=" + size + "\n";
        }
    } else if (kind == "alacritty") {
        text.replace(QRegularExpression(QStringLiteral("family = \"[^\"]*\"")), "family = \"" + family + "\"");
        text.replace(QRegularExpression(QStringLiteral("^size\\s*=.*$"), QRegularExpression::MultilineOption),
                     "size = " + size);
    } else if (kind == "kitty") {
        if (text.contains(QRegularExpression(QStringLiteral("^\\s*font_family\\s+"), QRegularExpression::MultilineOption)))
            text.replace(QRegularExpression(QStringLiteral("^\\s*font_family\\s+.*$"), QRegularExpression::MultilineOption),
                         "font_family " + family);
        else
            text += "\nfont_family " + family + "\n";
        if (text.contains(QRegularExpression(QStringLiteral("^\\s*font_size\\s+"), QRegularExpression::MultilineOption)))
            text.replace(QRegularExpression(QStringLiteral("^\\s*font_size\\s+.*$"), QRegularExpression::MultilineOption),
                         "font_size " + size + ".0");
        else
            text += "\nfont_size " + size + ".0\n";
    } else if (kind == "ghostty") {
        if (text.contains(QRegularExpression(QStringLiteral("^font-family\\s*="), QRegularExpression::MultilineOption)))
            text.replace(QRegularExpression(QStringLiteral("^font-family\\s*=.*$"), QRegularExpression::MultilineOption),
                         "font-family = \"" + family + "\"");
        else
            text += "\nfont-family = \"" + family + "\"\n";
        if (text.contains(QRegularExpression(QStringLiteral("^font-size\\s*="), QRegularExpression::MultilineOption)))
            text.replace(QRegularExpression(QStringLiteral("^font-size\\s*=.*$"), QRegularExpression::MultilineOption),
                         "font-size = " + size);
        else
            text += "\nfont-size = " + size + "\n";
    }
    return writeText(path, text);
}

bool Backend::writeShellToml(const Values &v) const {
    const QString path = shellTomlPath();
    QString text = readText(path);
    const QRegularExpression baseRe(QStringLiteral("(^[ \\t]*base-size[ \\t]*=[ \\t]*)\\d+"),
                                    QRegularExpression::MultilineOption);
    // Only replace inside the [font] section; the whole-file search is safe
    // because base-size is a [font]-only key in Omarchy's shell.toml.
    if (baseRe.match(text).hasMatch()) {
        text.replace(baseRe, "\\1" + QString::number(v.textSize));
    } else if (text.contains(
                   QRegularExpression(QStringLiteral("^[ \\t]*\\[font\\][ \\t]*$"), QRegularExpression::MultilineOption))) {
        text.replace(QRegularExpression(QStringLiteral("(^[ \\t]*\\[font\\][ \\t]*$)"),
                                        QRegularExpression::MultilineOption),
                     "\\1\nbase-size = " + QString::number(v.textSize));
    } else {
        if (!text.isEmpty() && !text.endsWith('\n'))
            text += "\n";
        text += "[font]\nbase-size = " + QString::number(v.textSize) + "\n";
    }
    return writeText(path, text);
}

bool Backend::backUp() const {
    const qint64 stamp = QDateTime::currentSecsSinceEpoch();
    struct Item {
        QString path;
        QString group;
    };
    const QList<Item> items{
        {fontconfigPath(), "fontconfig"}, {footPath(), "foot"},           {alacrittyPath(), "alacritty"},
        {kittyPath(), "kitty"},           {ghosttyPath(), "ghostty"},     {shellTomlPath(), "omarchy"},
    };
    bool ok = true;
    for (const auto &item : items) {
        if (!QFileInfo::exists(item.path))
            continue;
        QDir().mkpath(m_backupRoot + "/" + item.group);
        const QString name = QFileInfo(item.path).fileName();
        QString dest = m_backupRoot + "/" + item.group + "/" + name + ".bak." + QString::number(stamp);
        for (int n = 1; QFileInfo::exists(dest); ++n)
            dest = m_backupRoot + "/" + item.group + "/" + name + ".bak." + QString::number(stamp) + "-"
                   + QString::number(n);
        if (!QFile::copy(item.path, dest))
            ok = false;
    }
    // Rendering settings live in gsettings; keep a text copy too.
    QDir().mkpath(m_backupRoot + "/gsettings");
    const QString gs = QStringLiteral("font-name=%1\nmonospace-font-name=%2\ntext-scaling-factor=%3\n"
                                      "font-hinting=%4\nfont-antialiasing=%5\nfont-rgba-order=%6\n")
                           .arg(gsettingsGet("font-name"), gsettingsGet("monospace-font-name"),
                                gsettingsGet("text-scaling-factor"), gsettingsGet("font-hinting"),
                                gsettingsGet("font-antialiasing"), gsettingsGet("font-rgba-order"));
    QString gsPath = m_backupRoot + "/gsettings/gsettings.bak." + QString::number(stamp) + ".txt";
    for (int n = 1; QFileInfo::exists(gsPath); ++n)
        gsPath = m_backupRoot + "/gsettings/gsettings.bak." + QString::number(stamp) + "-" + QString::number(n) + ".txt";
    ok = writeText(gsPath, gs) && ok;
    return ok;
}

bool Backend::apply() {
    const Values v = current();

    if (!backUp())
        return false;

    bool ok = true;
    ok = writeFontsConf(v) && ok;
    ok = writeTerminal(footPath(), v, "foot") && ok;
    ok = writeTerminal(alacrittyPath(), v, "alacritty") && ok;
    ok = writeTerminal(kittyPath(), v, "kitty") && ok;
    ok = writeTerminal(ghosttyPath(), v, "ghostty") && ok;
    ok = writeShellToml(v) && ok;

    // GTK side. font-name and monospace-font-name carry the family and point
    // size; the scaling factor then multiplies it.
    const QString familyPt = v.systemFont + " " + QString::number(v.gtkFontPt);
    ok = gsettingsSet("font-name", familyPt) && ok;
    ok = gsettingsSet("monospace-font-name", familyPt) && ok;
    ok = gsettingsSet("text-scaling-factor", QString::number(v.gtkScaling, 'f', 4)) && ok;
    ok = gsettingsSet("font-antialiasing", v.antialiasing) && ok;
    ok = gsettingsSet("font-hinting", v.hinting) && ok;
    ok = gsettingsSet("font-rgba-order", v.rgbaOrder) && ok;
    // Make GTK honour the explicit hinting/antialiasing below rather than
    // choosing its own automatic mode.
    gsettingsSet("font-rendering", "manual");

    if (ok) {
        m_loaded = v;
        m_systemGtkScaling = v.gtkScaling;
        emit settingsChanged();
    }
    return ok;
}
