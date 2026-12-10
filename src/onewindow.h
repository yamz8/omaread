// One window for one library. A second `omaread open` hands its file to the
// window already there and leaves: two windows would each write the whole
// library when they close, and the last would undo the other's bookmarks,
// highlights and places.
#pragma once

#include <QLocalServer>
#include <QObject>
#include <QString>

class OneWindow : public QObject {
    Q_OBJECT
public:
    // The socket is named after the library, so a window on another library
    // (a test's, an agent's look) is no concern of this one.
    explicit OneWindow(const QString &library, QObject *parent = nullptr);

    // Gives the file (which may be empty: just come forward) to the window
    // that has the library, and says whether one took it.
    bool handOver(const QString &file, const QByteArray &activationToken = {});
    // Becomes the window others hand their files to.
    bool listen();

signals:
    void handed(const QString &file, const QByteArray &activationToken);

private:
    QString m_name;
    QLocalServer m_server;
};
