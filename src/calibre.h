#pragma once

#include <QFileSystemWatcher>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

// A calibre library, read from its own database as calibre left it. Its
// books stay where they are, and nothing in its folder is ever written.
class Calibre : public QObject {
    Q_OBJECT

public:
    struct Item {
        // The book's own name in calibre, the same when calibre moves its
        // files, as it does when a title or an author is corrected.
        QString uuid;
        // The one format of it Omaread reads best.
        QString path, title, author, series;
        // Every format of it there that Omaread reads, the best first.
        QStringList files;
        double seriesIndex = 0;
        // When it was added to calibre, in milliseconds.
        qint64 added = 0;
        // Its cover, or nothing, and the cover's width over its height.
        QString cover;
        double aspect = 0;
        qint64 size = 0;
        bool exists = false;
    };

    explicit Calibre(QObject *parent = nullptr);

    // The library calibre itself opens, from its settings; empty without one.
    static QString configuredFolder();
    // Whether a folder is a calibre library.
    static bool isLibrary(const QString &folder);
    // Reads a library's books; false when its database can't be read.
    static bool read(const QString &folder, QList<Item> *items);

    QString folder() const { return m_folder; }
    // Another library, not read until it's asked for.
    void setFolder(const QString &folder);
    // Reads the library in the background the first time it's asked for;
    // from then on it's followed, and read again when calibre changes it.
    void load();

    const QList<Item> &items() const { return m_items; }
    bool loading() const { return m_loading; }
    // The last reading failed; the books read before it are kept.
    bool failed() const { return m_failed; }

signals:
    void changed();

private:
    void start();
    void watch();

    QString m_folder;
    QList<Item> m_items;
    bool m_asked = false;
    bool m_loading = false;
    bool m_failed = false;
    // The database as it was when last read.
    QString m_stamp;
    int m_generation = 0;
    QFileSystemWatcher m_watcher;
    QTimer m_settle;
};
