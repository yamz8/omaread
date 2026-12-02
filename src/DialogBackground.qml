import QtQuick

// Every dialog's card, as in Omarchy's other apps: the page's color, a quiet
// edge, and the corners Hyprland gives windows (square on Omarchy's default).
Rectangle {
    color: theme.background
    border.width: 1
    border.color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.16)
    radius: theme.radius
}
