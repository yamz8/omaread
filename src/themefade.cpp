#include "themefade.h"

#include <QQmlEngine>
#include <QQuickWindow>

#include "theme.h"

QImage ThemeFade::requestImage(const QString &, QSize *size, const QSize &) {
    QMutexLocker lock(&m_mutex);
    if (size)
        *size = m_picture.size();
    return m_picture;
}

void ThemeFade::install(QQmlEngine &engine, QQuickWindow *window, Theme *theme) {
    auto *fade = new ThemeFade;
    // The engine owns the provider from here on.
    engine.addImageProvider("themefade", fade);
    QObject::connect(theme, &Theme::aboutToChange, window, [fade, window] {
        // A hidden window has nothing on screen to fade from.
        if (!window->isVisible())
            return;
        static int count = 0;
        QImage picture = window->grabWindow();
        {
            QMutexLocker lock(&fade->m_mutex);
            fade->m_picture = picture;
        }
        window->setProperty("themeSnapshot", QString("image://themefade/%1").arg(++count));
    });
}
