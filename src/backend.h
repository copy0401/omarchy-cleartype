#pragma once

#include <QHash>
#include <QObject>
#include <QProcess>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariantList>

#include <memory>

// The C++ side of Omarchy ClearType: reads the current font stack from the
// system's config files and gsettings, renders the four hinting previews with
// pango-view, and writes the chosen settings back (after backing the files up).
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString systemFont READ systemFont WRITE setSystemFont NOTIFY settingsChanged)
    Q_PROPERTY(QString terminalFont READ terminalFont WRITE setTerminalFont NOTIFY settingsChanged)
    Q_PROPERTY(QStringList fonts READ fonts NOTIFY fontsChanged)
    Q_PROPERTY(int textSize READ textSize WRITE setTextSize NOTIFY settingsChanged)
    Q_PROPERTY(double gtkScaling READ gtkScaling NOTIFY settingsChanged)
    Q_PROPERTY(int gtkFontPt READ gtkFontPt WRITE setGtkFontPt NOTIFY settingsChanged)
    Q_PROPERTY(int terminalFontSize READ terminalFontSize WRITE setTerminalFontSize NOTIFY settingsChanged)
    Q_PROPERTY(QString hinting READ hinting WRITE setHinting NOTIFY settingsChanged)
    Q_PROPERTY(QString antialiasing READ antialiasing WRITE setAntialiasing NOTIFY settingsChanged)
    Q_PROPERTY(QString rgbaOrder READ rgbaOrder WRITE setRgbaOrder NOTIFY settingsChanged)
    Q_PROPERTY(QString lcdFilter READ lcdFilter WRITE setLcdFilter NOTIFY settingsChanged)
    Q_PROPERTY(QVariantList hintingPreviews READ hintingPreviews NOTIFY previewsChanged)
    Q_PROPERTY(bool dirty READ dirty NOTIFY settingsChanged)
    Q_PROPERTY(bool previewFailed READ previewFailed NOTIFY previewsChanged)

public:
    // Empty arguments fall back to the real environment. Tests pass a temp
    // home, a temp backup root, and fake gsettings/fc-match/fc-list/pango-view.
    explicit Backend(const QString &home = {}, const QString &backupRoot = {}, const QString &gsettings = {},
                     const QString &pangoView = {}, const QString &fcMatch = {}, const QString &fcList = {},
                     QObject *parent = nullptr, int renderTimeoutMs = 10000);
    ~Backend() override;

    QString systemFont() const { return m_systemFont; }
    QString terminalFont() const { return m_terminalFont; }
    QStringList fonts() const { return m_fonts; }
    int textSize() const { return m_textSize; }
    double gtkScaling() const { return m_gtkScaling; }
    int gtkFontPt() const { return m_gtkFontPt; }
    int terminalFontSize() const { return m_terminalFontSize; }
    QString hinting() const { return m_hinting; }
    QString antialiasing() const { return m_antialiasing; }
    QString rgbaOrder() const { return m_rgbaOrder; }
    QString lcdFilter() const { return m_lcdFilter; }
    QVariantList hintingPreviews() const;
    bool dirty() const;
    bool previewFailed() const { return m_previewFailed; }

    void setSystemFont(const QString &value);
    void setTerminalFont(const QString &value);
    void setTextSize(int value);
    void setGtkFontPt(int value);
    void setTerminalFontSize(int value);
    void setHinting(const QString &value);
    void setAntialiasing(const QString &value);
    void setRgbaOrder(const QString &value);
    void setLcdFilter(const QString &value);

    // Re-reads everything from the system into the editable fields and marks
    // those values as the saved baseline.
    Q_INVOKABLE void load();
    // Backs up the files it touches, writes all settings atomically, and
    // reloads. Returns false if any write failed.
    Q_INVOKABLE bool apply();
    // Puts the editable fields back to the saved baseline.
    Q_INVOKABLE void revert();
    // Sets the background and foreground the previews are rendered on.
    Q_INVOKABLE void setPreviewColors(const QVariant &background, const QVariant &foreground);

signals:
    void settingsChanged();
    void fontsChanged();
    void previewsChanged();

private:
    struct Values {
        QString systemFont;
        QString terminalFont;
        int textSize = 12;
        double gtkScaling = 1.0;
        int gtkFontPt = 11;
        int terminalFontSize = 11;
        QString hinting = QStringLiteral("full");
        QString antialiasing = QStringLiteral("rgba");
        QString rgbaOrder = QStringLiteral("rgb");
        QString lcdFilter = QStringLiteral("default");
        bool operator==(const Values &other) const {
            return systemFont == other.systemFont && terminalFont == other.terminalFont
                   && textSize == other.textSize && qFuzzyCompare(gtkScaling, other.gtkScaling)
                   && gtkFontPt == other.gtkFontPt && terminalFontSize == other.terminalFontSize
                   && hinting == other.hinting && antialiasing == other.antialiasing
                   && rgbaOrder == other.rgbaOrder && lcdFilter == other.lcdFilter;
        }
    };

    Values current() const;
    void adopt(const Values &values);

    // Filenames for the config files the app reads and writes.
    QString fontconfigPath() const { return m_home + "/.config/fontconfig/fonts.conf"; }
    QString footPath() const { return m_home + "/.config/foot/foot.ini"; }
    QString alacrittyPath() const { return m_home + "/.config/alacritty/alacritty.toml"; }
    QString kittyPath() const { return m_home + "/.config/kitty/kitty.conf"; }
    QString ghosttyPath() const { return m_home + "/.config/ghostty/config"; }
    QString shellTomlPath() const { return m_home + "/.config/omarchy/shell.toml"; }

    bool run(const QString &program, const QStringList &arguments, QString *output) const;
    QString gsettingsGet(const QString &key) const;
    bool gsettingsSet(const QString &key, const QString &value) const;
    void readFonts();
    void readState();

    bool writeFontsConf(const Values &values) const;
    bool writeTerminal(const QString &path, const Values &values, const QString &kind) const;
    bool writeShellToml(const Values &values) const;
    bool backUp() const;

    static QString renderFontsConf(const Values &values);
    // Omarchy's formula: anchor 12px to 1.0 and quantize so the GTK font
    // lands on a whole point size, e.g. 16px with a 12pt font -> 1.3333.
    static double gtkScalingFor(int textSize, int gtkFontPt);

    // Preview rendering with pango-view, one process at a time.
    void schedulePreviews();
    void startPreviews();
    void renderNext();
    void onRenderFinished(int exitCode, QProcess::ExitStatus status);
    QString previewConfig(const QString &style) const;

    QString m_home;
    QString m_backupRoot;
    QString m_gsettings;
    QString m_pangoView;
    QString m_fcMatch;
    QString m_fcList;
    std::unique_ptr<QTemporaryDir> m_previewDir;

    QString m_systemFont;
    QString m_terminalFont;
    QStringList m_fonts;
    int m_textSize = 12;
    double m_gtkScaling = 1.0;
    int m_gtkFontPt = 11;
    int m_terminalFontSize = 11;
    QString m_hinting = QStringLiteral("full");
    QString m_antialiasing = QStringLiteral("rgba");
    QString m_rgbaOrder = QStringLiteral("rgb");
    QString m_lcdFilter = QStringLiteral("default");
    Values m_loaded;
    double m_systemGtkScaling = 1.0;

    QString m_previewBackground = QStringLiteral("#ffffff");
    QString m_previewForeground = QStringLiteral("#000000");
    QHash<QString, QString> m_previewFiles;
    QProcess m_renderProcess;
    QTimer m_renderDebounce;
    QTimer m_renderTimeout;
    int m_renderIndex = -1;
    int m_renderGeneration = 0;
    int m_renderingGeneration = -1;
    QString m_renderingStyle;
    bool m_renderPending = false;
    bool m_renderTimedOut = false;
    bool m_previewFailed = false;
};
