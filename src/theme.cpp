// Theme watching follows Omacut (MIT, David Heinemeier Hansson).
#include "theme.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>

namespace {

// dwm-titus's default theme, Nord, for whatever a theme leaves out and for
// when there is no themes.toml to read.
const QHash<QString, QColor> &defaults() {
    static const QHash<QString, QColor> colors{
        {"normfgcolor", QColor("#D8DEE9")}, {"normbgcolor", QColor("#434C5E")},
        {"selfgcolor", QColor("#ECEFF4")},  {"selbgcolor", QColor("#434C5E")},
        {"selbordercolor", QColor("#81A1C1")}, {"term_bg", QColor("#2E3440")},
        {"term_color1", QColor("#BF616A")}, {"term_color2", QColor("#A3BE8C")},
        {"term_color3", QColor("#EBCB8B")}, {"term_color4", QColor("#81A1C1")},
        {"term_color5", QColor("#B48EAD")}, {"term_color6", QColor("#88C0D0")},
    };
    return colors;
}

// An XDG base directory; a relative one is ignored, as dwm-titus does.
QString baseDirectory(const char *variable, const char *fallback) {
    const QString directory = qEnvironmentVariable(variable);
    return directory.startsWith('/') ? directory : QDir::homePath() + QLatin1String(fallback);
}

// `over` laid on `under` at an opacity, as the interface's tints are.
QColor blend(const QColor &under, const QColor &over, double opacity) {
    auto channel = [&](int below, int above) { return qRound(below * (1 - opacity) + above * opacity); };
    return QColor(channel(under.red(), over.red()), channel(under.green(), over.green()),
                  channel(under.blue(), over.blue()));
}

// WCAG relative luminance, and the contrast ratio built on it.
double luminance(const QColor &c) {
    auto linear = [](double v) { return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
}

double leastContrast(const QColor &text, const QList<QColor> &surfaces) {
    const double own = luminance(text);
    double least = 21;
    for (const QColor &surface : surfaces) {
        const double other = luminance(surface);
        least = std::min(least, (std::max(own, other) + .05) / (std::min(own, other) + .05));
    }
    return least;
}

// The color itself where it reads on every one of the surfaces, or else the
// nearest step toward black or white that does. Unlike a jump to black or
// white, that keeps its hue, so the colors of code stay apart. The target is
// a little over 4.5:1, for the rounding in the tints.
QColor readable(const QColor &color, const QList<QColor> &surfaces) {
    const QColor black(Qt::black), white(Qt::white);
    const QColor pole = leastContrast(black, surfaces) > leastContrast(white, surfaces) ? black : white;
    for (int step = 0; step < 50; ++step) {
        const QColor moved = blend(color, pole, step / 50.0);
        if (leastContrast(moved, surfaces) >= 4.6)
            return moved;
    }
    return pole;
}

} // namespace

QString Theme::userThemes() {
    return baseDirectory("XDG_CONFIG_HOME", "/.config") + "/dwm-titus/themes.toml";
}

QString Theme::managedThemes() {
    return baseDirectory("XDG_DATA_HOME", "/.local/share") + "/dwm-titus/config/themes.toml";
}

Theme::Theme(const QString &userFile, const QString &managedFile, QObject *parent)
    : QObject(parent), m_userFile(userFile), m_managedFile(managedFile) {
    // A theme change can touch the files more than once, so they're read a
    // moment after the first touch. Later ones don't put that off: the folders
    // watched hold other programs' files too, and a busy one would keep the
    // theme from ever changing.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(80);
    auto touched = [this] {
        if (!m_debounce.isActive())
            m_debounce.start();
    };
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, touched);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, touched);
    connect(&m_debounce, &QTimer::timeout, this, &Theme::reload);
    reload();
}

// The subset of TOML themes.toml is written in, read as dwm reads it: `[section]`
// and `key = value` lines, where a key's first value wins. [colors] is the
// single palette from before themes had names.
std::optional<Theme::Palette> Theme::readPalette(const QString &path) {
    // Only a regular file: opening a pipe would wait for its other end.
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
        return std::nullopt;

    static const QRegularExpression header(R"re(^\s*\[([^\[\]]+)\]\s*(?:#.*)?$)re");
    static const QRegularExpression entry(R"re(^\s*([A-Za-z0-9_-]+)\s*=\s*(?:"([^"]*)"|([^\s"#]+))\s*(?:#.*)?$)re");
    QHash<QString, QHash<QString, QString>> sections;
    QString section;
    const QStringList lines = QString::fromUtf8(file.readAll()).split('\n');
    for (const QString &line : lines) {
        if (const auto match = header.match(line); match.hasMatch()) {
            section = match.captured(1).trimmed();
        } else if (const auto match = entry.match(line); match.hasMatch()) {
            auto &values = sections[section];
            if (!values.contains(match.captured(1)))
                values.insert(match.captured(1), match.captured(2) + match.captured(3));
        }
    }
    if (sections.isEmpty())
        return std::nullopt;

    const QString active = sections.value("active").value("theme");
    const auto values = sections.value(active.isEmpty() ? "colors" : "theme." + active);
    static const QRegularExpression color("^#[0-9A-Fa-f]{6}$");
    Palette palette;
    for (auto it = values.begin(); it != values.end(); ++it)
        if (color.match(it.value()).hasMatch())
            palette.colors.insert(it.key(), QColor(it.value()));
    palette.light = values.value("dark_mode") == "false";
    return palette;
}

// The files themselves, for an edit in place, and the folders they're in, for
// one that replaces them. A folder that isn't there yet is waited for at the
// nearest one above it, and a linked file is followed to where it points.
void Theme::watch() {
    const auto watched = m_watcher.files() + m_watcher.directories();
    if (!watched.isEmpty())
        m_watcher.removePaths(watched);

    QStringList paths;
    for (const QString &file : {m_userFile, m_managedFile}) {
        const QString target = QFileInfo(file).symLinkTarget();
        for (const QString &path : {file, target}) {
            if (path.isEmpty())
                continue;
            if (QFileInfo::exists(path))
                paths << path;
            QString folder = QFileInfo(path).absolutePath();
            while (!QFileInfo::exists(folder) && folder != "/")
                folder = QFileInfo(folder).absolutePath();
            // And the one above, which sees the folder itself replaced.
            paths << folder << QFileInfo(folder).absolutePath();
        }
    }
    paths.removeDuplicates();
    m_watcher.addPaths(paths);
}

void Theme::reload() {
    // Watched before it's read, so a change in between isn't missed.
    watch();
    auto palette = readPalette(m_userFile);
    if (!palette)
        palette = readPalette(m_managedFile);
    const QHash<QString, QColor> own = palette ? palette->colors : QHash<QString, QColor>();

    // A role's key in the theme, or the key that stands in for it: the same
    // pairs as the dwm-titus panel's, for the roles it has.
    auto pick = [&own](const char *key, const char *standIn = "") {
        const QString first = QLatin1String(key), second = QLatin1String(standIn);
        return own.contains(first) ? own.value(first) : own.value(second, defaults().value(first));
    };
    const QColor background = pick("term_bg", "normbgcolor");
    const QColor surface = pick("normbgcolor", "term_bg");
    const QColor text = pick("normfgcolor");
    const QColor strong = pick("selfgcolor", "normfgcolor");
    const QColor accent = pick("selbordercolor");
    const QColor danger = pick("term_color1", "selbordercolor");

    // Where each color is drawn: the plain surfaces, and the tints on them
    // for the current line, a row or button under the pointer, the open file,
    // a selection and a banner.
    const QList<QColor> editor{background, blend(background, text, .05)};
    const QList<QColor> files{surface, blend(surface, text, .08)};
    auto anywhere = [&](const QColor &ink) {
        return QList<QColor>{background, surface, blend(surface, ink, .14), blend(background, ink, .12),
                             blend(background, danger, .14), blend(background, accent, .14)};
    };
    // Twice, as some of the tints are made of the text's own color.
    QColor foreground = readable(text, anywhere(text));
    foreground = readable(foreground, anywhere(foreground));
    const QList<QColor> marked{background, surface, blend(background, accent, .35), blend(surface, accent, .3)};

    // A button in the accent darkens under the pointer and when pressed, or
    // lightens where darkening would swallow its text.
    const QColor onAccent = readable(background, {accent});
    auto nudged = [&](int factor) {
        const QColor darker = accent.darker(factor);
        return leastContrast(onAccent, {darker}) >= 4.5 ? darker : accent.lighter(factor);
    };

    const QHash<QString, QColor> colors{
        {"background", background},
        {"surface", surface},
        {"foreground", foreground},
        {"brightForeground", readable(strong, marked)},
        {"secondaryForeground", readable(blend(text, background, .32), editor)},
        {"surfaceSecondaryForeground", readable(blend(text, surface, .32), files)},
        {"accent", accent},
        {"accentForeground", onAccent},
        {"accentHovered", nudged(108)},
        {"accentPressed", nudged(120)},
        {"accentText", readable(accent, editor)},
        {"red", readable(danger, editor)},
        {"green", readable(pick("term_color2", "selbordercolor"), editor)},
        {"yellow", readable(pick("term_color3", "selbgcolor"), editor)},
        {"blue", readable(pick("term_color4", "selbordercolor"), editor)},
        {"magenta", readable(pick("term_color5", "selbordercolor"), editor)},
        {"cyan", readable(pick("term_color6", "selbordercolor"), editor)},
    };
    const bool light = palette && palette->light;
    if (colors != m_colors || light != m_light) {
        m_colors = colors;
        m_light = light;
        emit changed();
    }
}
