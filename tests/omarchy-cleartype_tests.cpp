#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <sys/stat.h>
#include <unistd.h>

#include "backend.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QString readText(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// Writes an executable fake tool into dir, returning its path.
QString fakeTool(const QString &directory, const QString &name, const QByteArray &body) {
    const QString path = directory + "/" + name;
    write(path, "#!/bin/bash\n" + body);
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return path;
}

// A temp home with the same config layout the app edits, plus fake
// fc-match/fc-list/gsettings/pango-view so tests never touch the desktop.
struct Fixture {
    QTemporaryDir dir;
    QString gsState;
    QString pangoLog;
    QString fcMatch;
    QString fcList;
    QString gsettings;
    QString pangoView;
    QString home;

    Fixture() {
        home = dir.path() + "/home";
        gsState = dir.path() + "/gsettings.state";
        pangoLog = dir.path() + "/pango.log";
        write(gsState, "font-name=Test Mono 11\n"
                       "monospace-font-name=Test Mono 11\n"
                       "text-scaling-factor=1.1818\n"
                       "font-antialiasing=rgba\n"
                       "font-hinting=full\n"
                       "font-rgba-order=rgb\n");
        QDir().mkpath(home + "/.config/fontconfig");
        QDir().mkpath(home + "/.config/foot");
        QDir().mkpath(home + "/.config/alacritty");
        QDir().mkpath(home + "/.config/kitty");
        QDir().mkpath(home + "/.config/ghostty");
        QDir().mkpath(home + "/.config/omarchy");

        write(home + "/.config/fontconfig/fonts.conf",
              "<?xml version=\"1.0\"?>\n<fontconfig>\n"
              "  <match target=\"font\">\n"
              "    <edit name=\"hintstyle\" mode=\"assign\"><const>hintfull</const></edit>\n"
              "    <edit name=\"lcdfilter\" mode=\"assign\"><const>lcddefault</const></edit>\n"
              "  </match>\n</fontconfig>\n");
        write(home + "/.config/foot/foot.ini",
              "[main]\ninclude=~/.local/state/omarchy/current/theme/foot.ini\n"
              "font=Test Mono:size=11\npad=14x14\n");
        write(home + "/.config/alacritty/alacritty.toml",
              "[font]\nnormal = { family = \"Test Mono\" }\nbold = { family = \"Test Mono\" }\n"
              "italic = { family = \"Test Mono\" }\nsize = 11\n");
        write(home + "/.config/kitty/kitty.conf",
              "font_size 11.0\nfont_family Test Mono\n");
        write(home + "/.config/ghostty/config",
              "font-family = \"Test Mono\"\nfont-size = 11\n");
        write(home + "/.config/omarchy/shell.toml", "[font]\nbase-size = 14\n");

        fcMatch = fakeTool(dir.path(), "fc-match", "printf 'Test Mono\\n'\n");
        fcList = fakeTool(dir.path(), "fc-list",
                          "printf 'Test Mono,Test Mono Alias\\nOther Mono\\nNoto Color Emoji\\n'\n");

        const QByteArray gs = ("state='" + gsState.toUtf8() + "'\n"
                               "case \"$1\" in\n"
                               "  get) key=\"$3\"; v=$(grep \"^$key=\" \"$state\" 2>/dev/null | head -1 | cut -d= -f2-); "
                               "case \"$key\" in text-scaling-factor) printf '%s\\n' \"$v\";; "
                               "*) printf \"'%s'\\n\" \"$v\";; esac ;;\n"
                               "  set) key=\"$3\"; v=\"$4\"; v=\"${v#\\'}\"; v=\"${v%\\'}\"; "
                               "{ grep -v \"^$key=\" \"$state\" 2>/dev/null; "
                               "printf '%s=%s\\n' \"$key\" \"$v\"; } > \"$state.tmp\"; mv \"$state.tmp\" \"$state\" ;;\n"
                               "esac\n");
        gsettings = fakeTool(dir.path(), "gsettings", gs);

        // A valid 1x1 PNG, so QQuickImage in the window test decodes it without
        // warnings, and the fontconfig file used is logged for the test.
        const QByteArray pv = ("log='" + pangoLog.toUtf8() + "'\n"
                               "out=''\n"
                               "for a in \"$@\"; do case \"$a\" in --output=*) out=\"${a#--output=}\";; esac; done\n"
                               "printf '%s\\n' \"$FONTCONFIG_FILE\" >> \"$log\"\n"
                               "if [ -n \"$out\" ]; then printf "
                               "'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==' "
                               "| base64 -d > \"$out\"; fi\n"
                               "exit 0\n");
        pangoView = fakeTool(dir.path(), "pango-view", pv);
    }

    Backend *backend(QObject *parent = nullptr) const {
        return new Backend(home, dir.path() + "/backups", gsettings, pangoView, fcMatch, fcList, parent);
    }

    QString gsValue(const QString &key) const {
        for (const QString &line : readText(gsState).split('\n')) {
            if (line.startsWith(key + "="))
                return line.mid(key.size() + 1);
        }
        return {};
    }
};

} // namespace

class OmarchyCleartypeTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void backendReadsCurrentState() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());

        QCOMPARE(backend->systemFont(), QString("Test Mono"));
        QCOMPARE(backend->terminalFont(), QString("Test Mono"));
        QCOMPARE(backend->textSize(), 14);
        QCOMPARE(backend->gtkFontPt(), 11);
        QCOMPARE(backend->terminalFontSize(), 11);
        QVERIFY(qAbs(backend->gtkScaling() - 1.1818) < 0.0001);
        QCOMPARE(backend->hinting(), QString("full"));
        QCOMPARE(backend->antialiasing(), QString("rgba"));
        QCOMPARE(backend->rgbaOrder(), QString("rgb"));
        QCOMPARE(backend->lcdFilter(), QString("default"));
        QVERIFY(!backend->dirty());
        // Both the canonical family and the alias appear in the list; emoji
        // fonts are left out.
        QVERIFY(backend->fonts().contains("Test Mono"));
        QVERIFY(backend->fonts().contains("Test Mono Alias"));
        QVERIFY(!backend->fonts().contains("Noto Color Emoji"));
    }

    void gtkScalingFollowsTheOmarchyFormula() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());

        // 16px with a 16pt GTK font: round(16 * 16 / 12) / 16 = 21/16.
        backend->setGtkFontPt(16);
        backend->setTextSize(16);
        QVERIFY(qAbs(backend->gtkScaling() - 1.3125) < 0.000001);
        QVERIFY(backend->dirty());

        // Same size with a 12pt GTK font: 16/12.
        backend->setGtkFontPt(12);
        QVERIFY(qAbs(backend->gtkScaling() - (16.0 / 12.0)) < 0.000001);
        QCOMPARE(QString::number(backend->gtkScaling(), 'f', 4), QString("1.3333"));

        // A stored scaling that disagrees with the formula is flagged dirty
        // and corrected on apply.
        Fixture drift;
        QFile state(drift.gsState);
        QVERIFY(state.open(QIODevice::ReadOnly));
        QString text = QString::fromUtf8(state.readAll());
        state.close();
        text.replace("text-scaling-factor=1.1818", "text-scaling-factor=1.0000");
        QVERIFY(state.open(QIODevice::WriteOnly | QIODevice::Truncate));
        state.write(text.toUtf8());
        state.close();
        std::unique_ptr<Backend> drifted(drift.backend());
        QVERIFY(qAbs(drifted->gtkScaling() - 1.1818) < 0.0001);
        QVERIFY(drifted->dirty());
        QVERIFY(drifted->apply());
        QVERIFY(!drifted->dirty());
        QCOMPARE(drift.gsValue("text-scaling-factor"), QString("1.1818"));
    }

    void applyWritesEveryConfigAndBacksUp() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());

        backend->setSystemFont("Other Mono");
        backend->setTerminalFont("Other Mono");
        backend->setTextSize(17);
        backend->setGtkFontPt(13);
        backend->setTerminalFontSize(13);
        backend->setHinting("medium");
        backend->setAntialiasing("rgba");
        backend->setRgbaOrder("bgr");
        backend->setLcdFilter("light");
        QVERIFY(backend->dirty());

        QVERIFY(backend->apply());
        QVERIFY(!backend->dirty());

        const QString fontsConf = readText(fx.home + "/.config/fontconfig/fonts.conf");
        QVERIFY(fontsConf.contains("<string>Other Mono</string>"));
        QVERIFY(fontsConf.contains("<const>hintmedium</const>"));
        QVERIFY(fontsConf.contains("<const>bgr</const>"));
        QVERIFY(fontsConf.contains("<const>lcdlight</const>"));
        QVERIFY(fontsConf.contains("<int>100</int>"));

        const QString foot = readText(fx.home + "/.config/foot/foot.ini");
        QVERIFY(foot.contains("font=Other Mono:size=13"));
        QVERIFY(foot.contains("include=~/.local/state/omarchy/current/theme/foot.ini"));
        QVERIFY(foot.contains("pad=14x14"));

        const QString alacritty = readText(fx.home + "/.config/alacritty/alacritty.toml");
        QVERIFY(alacritty.contains("family = \"Other Mono\""));
        QVERIFY(alacritty.contains("size = 13"));

        const QString kitty = readText(fx.home + "/.config/kitty/kitty.conf");
        QVERIFY(kitty.contains("font_family Other Mono"));
        QVERIFY(kitty.contains("font_size 13.0"));

        const QString ghostty = readText(fx.home + "/.config/ghostty/config");
        QVERIFY(ghostty.contains("font-family = \"Other Mono\""));
        QVERIFY(ghostty.contains("font-size = 13"));

        QVERIFY(readText(fx.home + "/.config/omarchy/shell.toml").contains("base-size = 17"));

        QCOMPARE(fx.gsValue("font-name"), QString("Other Mono 13"));
        QCOMPARE(fx.gsValue("monospace-font-name"), QString("Other Mono 13"));
        QCOMPARE(fx.gsValue("text-scaling-factor"), QString("1.3846"));
        QCOMPARE(fx.gsValue("font-antialiasing"), QString("rgba"));
        QCOMPARE(fx.gsValue("font-hinting"), QString("medium"));
        QCOMPARE(fx.gsValue("font-rgba-order"), QString("bgr"));
        QCOMPARE(fx.gsValue("font-rendering"), QString("manual"));

        // Every touched file and gsettings snapshot was backed up.
        const QDir backups(fx.dir.path() + "/backups");
        QVERIFY(!QDir(backups.filePath("fontconfig")).entryList({"fonts.conf.bak.*"}, QDir::Files).isEmpty());
        QVERIFY(!QDir(backups.filePath("foot")).entryList({"foot.ini.bak.*"}, QDir::Files).isEmpty());
        QVERIFY(!QDir(backups.filePath("alacritty")).entryList({"alacritty.toml.bak.*"}, QDir::Files).isEmpty());
        QVERIFY(!QDir(backups.filePath("kitty")).entryList({"kitty.conf.bak.*"}, QDir::Files).isEmpty());
        QVERIFY(!QDir(backups.filePath("ghostty")).entryList({"config.bak.*"}, QDir::Files).isEmpty());
        QVERIFY(!QDir(backups.filePath("omarchy")).entryList({"shell.toml.bak.*"}, QDir::Files).isEmpty());
        QVERIFY(!QDir(backups.filePath("gsettings")).entryList({"gsettings.bak.*.txt"}, QDir::Files).isEmpty());
    }

    void applyCreatesMissingDirectoriesAndFiles() {
        Fixture fx;
        QDir(fx.home + "/.config/omarchy").removeRecursively();
        std::unique_ptr<Backend> backend(fx.backend());
        backend->setTextSize(19);
        QVERIFY(backend->apply());
        QVERIFY(readText(fx.home + "/.config/omarchy/shell.toml").contains("[font]"));
        QVERIFY(readText(fx.home + "/.config/omarchy/shell.toml").contains("base-size = 19"));
    }

    void revertRestoresTheBaseline() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());
        backend->setHinting("none");
        backend->setTextSize(19);
        backend->setSystemFont("Other Mono");
        QVERIFY(backend->dirty());
        backend->revert();
        QVERIFY(!backend->dirty());
        QCOMPARE(backend->hinting(), QString("full"));
        QCOMPARE(backend->textSize(), 14);
        QCOMPARE(backend->systemFont(), QString("Test Mono"));
        // Nothing was written until Apply.
        QVERIFY(!QFileInfo::exists(fx.home + "/.config/fontconfig/fonts.conf.bak"));
    }

    void previewsRenderEachHintingStyle() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());
        QSignalSpy spy(backend.get(), &Backend::previewsChanged);
        backend->setRgbaOrder("bgr");
        backend->setLcdFilter("light");
        backend->setHinting("medium");
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() > 0, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(backend->hintingPreviews().size() == 4, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!backend->hintingPreviews().value(0).toMap().value("path").toString().isEmpty(), 5000);

        const auto previews = backend->hintingPreviews();
        QStringList styles;
        QString previewDir;
        for (const auto &row : previews) {
            const auto map = row.toMap();
            styles << map.value("style").toString();
            QVERIFY(!map.value("path").toString().isEmpty());
            QVERIFY(QFileInfo::exists(map.value("path").toString()));
            const QString dir = QFileInfo(map.value("path").toString()).absolutePath();
            if (previewDir.isEmpty())
                previewDir = dir;
            QCOMPARE(dir, previewDir);
        }
        QCOMPARE(styles, (QStringList{"none", "slight", "medium", "full"}));

        // The preview directory is a fresh 0700 directory owned by us, not a
        // predictable name in the shared temp directory.
        struct stat st {};
        QVERIFY(::lstat(QFile::encodeName(previewDir).constData(), &st) == 0);
        QVERIFY(S_ISDIR(st.st_mode));
        QCOMPARE(st.st_uid, ::geteuid());
        QCOMPARE(st.st_mode & 0077, 0);
        QVERIFY(!previewDir.endsWith(QString::number(reinterpret_cast<quintptr>(backend.get()))));

        // Each render got a fontconfig file forcing its own hintstyle, matching
        // the current antialiasing and lcd filter settings.
        const QStringList configs = readText(fx.pangoLog).split('\n', Qt::SkipEmptyParts);
        QCOMPARE(configs.size(), 4);
        const QList<QPair<QString, QString>> expected{{"hintnone", "lcdlight"}, {"hintslight", "lcdlight"},
                                                      {"hintmedium", "lcdlight"}, {"hintfull", "lcdlight"}};
        for (int i = 0; i < 4; ++i) {
            const QString conf = readText(configs.at(i));
            QVERIFY2(conf.contains(expected.at(i).first), qPrintable(conf));
            QVERIFY2(conf.contains(expected.at(i).second), qPrintable(conf));
            QVERIFY(conf.contains("<const>bgr</const>"));
            QVERIFY(conf.contains("antialias\" mode=\"assign\" binding=\"strong\"><bool>true"));
        }
    }

    void previewKeepsOnlyTheCurrentGeneration() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());
        QSignalSpy spy(backend.get(), &Backend::previewsChanged);
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() > 0, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!backend->hintingPreviews().value(0).toMap().value("path").toString().isEmpty(), 5000);
        const QString firstDir = QFileInfo(backend->hintingPreviews().value(0).toMap().value("path").toString()).absolutePath();
        QCOMPARE(QDir(firstDir).entryList(QDir::Files).size(), 8); // 4 configs + 4 images

        // Render several newer generations; the old PNGs (and their
        // fontconfig files) must not accumulate in the temp directory.
        for (int i = 0; i < 6; ++i) {
            backend->setHinting(i % 2 ? "slight" : "medium");
            QTRY_VERIFY_WITH_TIMEOUT(spy.count() > i + 1, 5000);
        }
        QTRY_VERIFY_WITH_TIMEOUT(
            QDir(firstDir).entryList(QDir::Files).filter(QRegularExpression("^hint-")).size() == 4, 5000);
        const QFileInfoList entries = QDir(firstDir).entryInfoList(QDir::Files);
        QCOMPARE(entries.size(), 8);
        const QString generation = QRegularExpression("hint-none-(\\d+)\\.png$")
                                       .match(backend->hintingPreviews().value(0).toMap().value("path").toString())
                                       .captured(1);
        QVERIFY(!generation.isEmpty());
        for (const auto &row : backend->hintingPreviews())
            QVERIFY(row.toMap().value("path").toString().contains("-" + generation + ".png"));
    }

    void stalledPreviewRendererTimesOut() {
        // A pango-view that never exits must be killed so previews fail
        // instead of hanging with a process and temp files held forever.
        QTemporaryDir tools;
        const QString bin = tools.path() + "/bin";
        QVERIFY(QDir().mkpath(bin));
        const auto fake = [&](const QString &name, const QByteArray &script) {
            const QString path = bin + "/" + name;
            write(path, "#!/bin/sh\n" + script);
            QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
            return path;
        };
        const QString fcMatch = fake("fc-match", "printf 'Test Mono\\n'\n");
        const QString fcList = fake("fc-list", "printf 'Test Mono\\n'\n");
        const QString gsettings = fake("gsettings",
                                       "case \"$1\" in get) case \"$3\" in text-scaling-factor) printf '1\\n';; *) printf \"'x'\\n\";; esac;; esac\n");
        const QString slowPango = fake("pango-view", "exec sleep 30\n");

        Fixture fx;
        Backend backend(fx.home, fx.dir.path() + "/backups", gsettings, slowPango, fcMatch, fcList, nullptr, 120);
        QSignalSpy spy(&backend, &Backend::previewsChanged);
        backend.setHinting("slight");
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() > 0, 5000);
        QVERIFY(backend.previewFailed());
    }

    void applyThenReloadKeepsSettings() {
        Fixture fx;
        std::unique_ptr<Backend> backend(fx.backend());
        backend->setHinting("slight");
        backend->setLcdFilter("legacy");
        backend->setAntialiasing("grayscale");
        backend->setRgbaOrder("vrgb");
        QVERIFY(backend->apply());
        backend->load();
        QCOMPARE(backend->hinting(), QString("slight"));
        QCOMPARE(backend->lcdFilter(), QString("legacy"));
        QCOMPARE(backend->antialiasing(), QString("grayscale"));
        QCOMPARE(backend->rgbaOrder(), QString("vrgb"));
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language, theme, and fixture home, so the test never depends
        // on the desktop's.
        Fixture fx;
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        std::unique_ptr<Backend> backend(fx.backend());

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", backend.get());
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // The preview cards render asynchronously; wait until the backend has
        // them so the Repeater is populated.
        QTRY_VERIFY_WITH_TIMEOUT(backend->hintingPreviews().value(0).toMap().value("path").toString().size() > 0, 5000);

        auto *applyButton = item(window->contentItem(), "applyButton");
        QVERIFY(applyButton);
        auto *revertButton = item(window->contentItem(), "revertButton");
        QVERIFY(revertButton);
        QVERIFY(!applyButton->property("enabled").toBool());
        QVERIFY(!revertButton->property("enabled").toBool());

        // Selecting a hinting sample dirties the settings and applies with Space.
        backend->setHinting("slight");
        QTRY_VERIFY(applyButton->property("enabled").toBool());
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_VERIFY(!backend->dirty());
        QVERIFY(readText(fx.home + "/.config/fontconfig/fonts.conf").contains("<const>hintslight</const>"));
        QCOMPARE(fx.gsValue("font-hinting"), QString("slight"));

        // Escape reverts pending edits.
        backend->setTextSize(19);
        QTRY_VERIFY(applyButton->property("enabled").toBool());
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!backend->dirty());
        QCOMPARE(backend->textSize(), 14);

        // Help opens on ? and closes on Escape.
        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmarchyCleartypeTests)
#include "omarchy-cleartype_tests.moc"
