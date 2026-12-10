#include "onewindow.h"

#include <QCryptographicHash>
#include <QDir>
#include <QLocalSocket>
#include <QStandardPaths>

OneWindow::OneWindow(const QString &library, QObject *parent) : QObject(parent) {
    QString directory = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (directory.isEmpty())
        directory = QDir::tempPath();
    const QByteArray which = QCryptographicHash::hash(QDir::cleanPath(library).toUtf8(), QCryptographicHash::Sha1).toHex().left(12);
    m_name = directory + "/omaread-" + QString::fromLatin1(which) + ".sock";
    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, [this] {
        while (QLocalSocket *socket = m_server.nextPendingConnection()) {
            connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
            // One message: the file, a newline, the launcher's activation token, a newline.
            connect(socket, &QLocalSocket::readyRead, socket, [this, socket] {
                if (socket->property("taken").toBool() || socket->bytesAvailable() > 64 * 1024)
                    return socket->abort();
                if (socket->peek(64 * 1024).count('\n') < 2)
                    return; // not all here yet, or a window only asking whether this one is
                const QByteArray file = socket->readLine().chopped(1);
                const QByteArray token = socket->readLine().chopped(1);
                socket->setProperty("taken", true);
                socket->write("ok\n");
                socket->flush();
                socket->disconnectFromServer();
                emit handed(QString::fromUtf8(file), token);
            });
        }
    });
}

bool OneWindow::handOver(const QString &file, const QByteArray &activationToken) {
    QLocalSocket socket;
    socket.connectToServer(m_name);
    if (!socket.waitForConnected(500))
        return false;
    QByteArray token = activationToken;
    socket.write(file.toUtf8().replace('\n', ' ') + '\n' + token.replace('\n', ' ') + '\n');
    // A window that doesn't answer is hung or gone: better a second window than none.
    return socket.waitForBytesWritten(1000) && socket.waitForReadyRead(2000) && socket.readLine() == "ok\n";
}

bool OneWindow::listen() {
    // Asked first, not found out by failing: with its access narrowed to
    // the user, Qt makes the socket aside and moves it into place, which
    // would take the place of a window already listening.
    QLocalSocket socket;
    socket.connectToServer(m_name);
    if (socket.waitForConnected(500))
        return false;
    // What is left there is the socket of a window that crashed.
    QLocalServer::removeServer(m_name);
    return m_server.listen(m_name);
}
