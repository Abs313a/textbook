#pragma once

#include <QColor>
#include <QFileSystemWatcher>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <optional>

// The active dwm-titus theme, followed live. The surfaces and the accent are
// the theme's own, in the roles the dwm-titus panel gives them; a color that
// text is drawn in moves toward black or white where the theme's own would be
// hard to read, only as far as it takes to reach a 4.5:1 contrast.
class Theme : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool light READ light NOTIFY changed)
    // Behind the text and dialogs, and behind the files and the find bar.
    Q_PROPERTY(QColor background READ background NOTIFY changed)
    Q_PROPERTY(QColor surface READ surface NOTIFY changed)
    // Text on either of them.
    Q_PROPERTY(QColor foreground READ foreground NOTIFY changed)
    Q_PROPERTY(QColor brightForeground READ brightForeground NOTIFY changed)
    // Quieter text: one for the background, one for the surface.
    Q_PROPERTY(QColor secondaryForeground READ secondaryForeground NOTIFY changed)
    Q_PROPERTY(QColor surfaceSecondaryForeground READ surfaceSecondaryForeground NOTIFY changed)
    // The accent as a fill or an edge, that fill under the pointer and
    // pressed, text on it, and text in it.
    Q_PROPERTY(QColor accent READ accent NOTIFY changed)
    Q_PROPERTY(QColor accentHovered READ accentHovered NOTIFY changed)
    Q_PROPERTY(QColor accentPressed READ accentPressed NOTIFY changed)
    Q_PROPERTY(QColor accentForeground READ accentForeground NOTIFY changed)
    Q_PROPERTY(QColor accentText READ accentText NOTIFY changed)
    // Text on the background: problems, and the colors of code.
    Q_PROPERTY(QColor red READ red NOTIFY changed)
    Q_PROPERTY(QColor green READ green NOTIFY changed)
    Q_PROPERTY(QColor yellow READ yellow NOTIFY changed)
    Q_PROPERTY(QColor blue READ blue NOTIFY changed)
    Q_PROPERTY(QColor magenta READ magenta NOTIFY changed)
    Q_PROPERTY(QColor cyan READ cyan NOTIFY changed)
    // The interface's text size in px. Qt scales it with the desktop's text
    // size, which X11 announces as a DPI.
    Q_PROPERTY(int textSize READ textSize CONSTANT)

public:
    // The user's themes.toml, and the copy dwm-titus manages for when there
    // is none. Tests pass their own.
    explicit Theme(const QString &userFile = userThemes(), const QString &managedFile = managedThemes(),
                   QObject *parent = nullptr);

    static QString userThemes();
    static QString managedThemes();

    bool light() const { return m_light; }
    QColor background() const { return m_colors.value("background"); }
    QColor surface() const { return m_colors.value("surface"); }
    QColor foreground() const { return m_colors.value("foreground"); }
    QColor brightForeground() const { return m_colors.value("brightForeground"); }
    QColor secondaryForeground() const { return m_colors.value("secondaryForeground"); }
    QColor surfaceSecondaryForeground() const { return m_colors.value("surfaceSecondaryForeground"); }
    QColor accent() const { return m_colors.value("accent"); }
    QColor accentHovered() const { return m_colors.value("accentHovered"); }
    QColor accentPressed() const { return m_colors.value("accentPressed"); }
    QColor accentForeground() const { return m_colors.value("accentForeground"); }
    QColor accentText() const { return m_colors.value("accentText"); }
    QColor red() const { return m_colors.value("red"); }
    QColor green() const { return m_colors.value("green"); }
    QColor yellow() const { return m_colors.value("yellow"); }
    QColor blue() const { return m_colors.value("blue"); }
    QColor magenta() const { return m_colors.value("magenta"); }
    QColor cyan() const { return m_colors.value("cyan"); }
    int textSize() const { return 13; }

    // The active theme's colors by their key in themes.toml (term_bg,
    // selbordercolor, ...).
    struct Palette {
        QHash<QString, QColor> colors;
        bool light = false;
    };
    // Nothing when the file can't be read or sets nothing at all.
    static std::optional<Palette> readPalette(const QString &path);

signals:
    void changed();

private:
    void watch();
    void reload();

    QString m_userFile;
    QString m_managedFile;
    QHash<QString, QColor> m_colors;
    bool m_light = false;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
};
