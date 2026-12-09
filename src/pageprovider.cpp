#include "pageprovider.h"

QImage PageProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize) {
    QImage result;
    if (id == "grain/white" || id == "grain/black")
        result = grain(id == "grain/white" ? Qt::white : Qt::black);
    else if (const auto book = m_open->get())
        result = image(*book, id, requestedSize);
    // A request for a book that has since been closed or replaced is
    // answered, blank, rather than failed: its image is about to be replaced.
    if (result.isNull()) {
        result = QImage(1, 1, QImage::Format_ARGB32);
        result.fill(Qt::transparent);
    }
    if (size)
        *size = result.size();
    return result;
}

QImage PageProvider::image(const Book &book, const QString &id, const QSize &requestedSize) {
    const QStringList parts = id.split('/');
    if (parts.size() < 3 || parts[1].toInt() != book.id)
        return {};
    if (parts[0] == "page") {
        const QColor background = parts.size() >= 5 ? QColor("#" + parts[3]) : QColor();
        const QColor foreground = parts.size() >= 5 ? QColor("#" + parts[4]) : QColor();
        return book.renderPage(parts[2].toInt(), requestedSize, background, foreground);
    }
    if (parts[0] == "res" || parts[0] == "ink") {
        QImage image = book.resource(QString::fromUtf8(QByteArray::fromHex(parts[2].toLatin1())));
        if (!image.isNull() && requestedSize.isValid() && !requestedSize.isEmpty()
            && (image.width() > requestedSize.width() || image.height() > requestedSize.height()))
            image = image.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (parts[0] == "ink" && parts.size() >= 4 && !image.isNull())
            image = Book::inked(image, QColor("#" + parts[3]));
        return image;
    }
    return {};
}

QImage PageProvider::grain(const QColor &color) {
    QImage image(128, 128, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            // An integer hash of the pixel's place, so the tile is the same
            // on every run and has no rows or repeats a regular pattern would.
            quint32 h = quint32(x) * 0x9E3779B1u ^ quint32(y) * 0x85EBCA77u;
            h ^= h >> 15;
            h *= 0x2C1B3C6Du;
            h ^= h >> 12;
            h *= 0x297A2D39u;
            h ^= h >> 15;
            const int alpha = int(h & 0xFF);
            line[x] = qPremultiply(qRgba(color.red(), color.green(), color.blue(), alpha));
        }
    }
    return image;
}
