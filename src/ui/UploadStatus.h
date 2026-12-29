#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

class QWidget;

namespace Aurora {

class ImmichClient;

// Shows uploads in the same progress toast downloads use, whatever queued them
// (the Library, the clipboard or Folder Sync). Uploads can't be cancelled, so
// the toast has no button.
class UploadStatus final : public QObject {
    Q_OBJECT

public:
    UploadStatus(ImmichClient *client, QWidget *window, QObject *parent = nullptr);

    // An upload failed; with willRetry it stays in the queue.
    void reportFailure(const QString &message, bool willRetry);
    void reportResuming();

signals:
    // A batch is over and this many files are now on the server.
    void finished(int onServer);

private:
    void handleProgress(const QString &filePath, qint64 sent, qint64 total);
    void handleUploaded(const QString &filePath, const QString &assetId, bool duplicate);
    void handleQueueChanged(int pending);
    void show(const QString &message);
    void hide();
    void finish();
    QString progressText(const QString &name, int percent) const;

    ImmichClient *m_client;
    QPointer<QWidget> m_window;
    QString m_lastName;
    QString m_lastError;
    bool m_showing = false;
    int m_uploaded = 0;
    int m_duplicates = 0;
    int m_failed = 0;
};

} // namespace Aurora
