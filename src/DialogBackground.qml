import QtQuick

// Every dialog's panel: the theme's background and a quiet border, with square
// corners like dwm's windows and the panel's popups.
Rectangle {
    color: theme.background
    border.width: 1
    border.color: win.tint(theme.foreground, 0.16)
}
