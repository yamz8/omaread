#pragma once

#include <QImage>
#include <QMutex>
#include <QQuickImageProvider>

class QQmlEngine;
class QQuickWindow;
class Theme;

// A theme switch fades from the old colors to the new rather than snapping:
// just before the palette changes, the window is drawn into a picture, served
// as image://themefade/<n>, and its root's themeSnapshot property is set to
// that address for the window to lay over itself and fade out.
class ThemeFade : public QQuickImageProvider {
public:
    ThemeFade() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;

    // Registers the provider with the engine and follows the theme for the window.
    static void install(QQmlEngine &engine, QQuickWindow *window, Theme *theme);

private:
    QMutex m_mutex;
    QImage m_picture;
};
