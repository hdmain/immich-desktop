#include "ui/UploadStatus.h"

#include "core/ImmichClient.h"
#include "ui/widgets/Toast.h"

#include <QFileInfo>
#include <QStringList>

namespace Aurora {

UploadStatus::UploadStatus(ImmichClient *client, QWidget *window, QObject *parent)
    : QObject(parent)
    , m_client(client)
    , m_window(window)
{
    connect(m_client, &ImmichClient::uploadProgress, this, &UploadStatus::handleProgress);
    connect(m_client, &ImmichClient::assetUploaded, this, &UploadStatus::handleUploaded);
    connect(m_client, &ImmichClient::uploadQueueChanged, this, &UploadStatus::handleQueueChanged);
}

void UploadStatus::handleProgress(const QString &filePath, qint64 sent, qint64 total)
{
    if (total <= 0) // Qt reports 0 of 0 once a request is done.
        return;
    show(progressText(QFileInfo(filePath).fileName(), int(sent * 100 / total)));
}

void UploadStatus::handleUploaded(const QString &filePath, const QString &, bool duplicate)
{
    m_lastName = QFileInfo(filePath).fileName();
    ++(duplicate ? m_duplicates : m_uploaded);
    if (m_client->pendingUploadCount() == 0)
        finish();
}

void UploadStatus::handleQueueChanged(int pending)
{
    if (pending <= 0) {
        if (m_showing)
            finish();
        return;
    }
    if (!m_client->isOnline()) {
        hide();
        Toast::showInfo(m_window, tr("%n file(s) waiting to upload", nullptr, pending));
    } else if (!m_showing) {
        show(tr("Uploading %n file(s)…", nullptr, pending));
    }
}

void UploadStatus::reportFailure(const QString &message, bool willRetry)
{
    const int pending = m_client->pendingUploadCount();
    if (!willRetry) {
        ++m_failed;
        m_lastError = message;
        if (pending == 0) {
            finish();
            return;
        }
    }
    Toast::showMessage(m_window, willRetry
                                     ? tr("%1 (%2 left)").arg(message).arg(pending)
                                     : tr("Upload failed: %1").arg(message));
}

void UploadStatus::reportResuming()
{
    Toast::showInfo(m_window, tr("Back online, resuming uploads…"));
}

void UploadStatus::show(const QString &message)
{
    if (m_showing) {
        Toast::setProgressText(m_window, message, Toast::Transfer::Upload);
        return;
    }
    m_showing = true;
    Toast::showProgress(m_window, message, {}, {}, Toast::Transfer::Upload);
}

void UploadStatus::hide()
{
    m_showing = false;
    Toast::finishProgress(m_window, Toast::Transfer::Upload);
}

// The outcome, worded and styled like a download's.
void UploadStatus::finish()
{
    hide();
    const int total = m_uploaded + m_duplicates + m_failed;
    const int onServer = m_uploaded + m_duplicates;
    if (total == 1) {
        if (m_uploaded == 1)
            Toast::showInfo(m_window, tr("Uploaded %1").arg(m_lastName));
        else if (m_duplicates == 1)
            Toast::showInfo(m_window, tr("Already on server: %1").arg(m_lastName));
        else
            Toast::showMessage(m_window, tr("Upload failed: %1").arg(m_lastError));
    } else if (total > 1) {
        QStringList parts{tr("%n uploaded", nullptr, m_uploaded)};
        if (m_duplicates > 0)
            parts << tr("%n skipped", nullptr, m_duplicates);
        if (m_failed > 0)
            parts << tr("%n failed", nullptr, m_failed);
        const QString summary = parts.join(QStringLiteral(", "));
        if (m_failed > 0)
            Toast::showMessage(m_window, tr("%1 (%2)").arg(summary, m_lastError));
        else
            Toast::showInfo(m_window, summary);
    }
    m_uploaded = m_duplicates = m_failed = 0;
    m_lastName.clear();
    m_lastError.clear();
    if (onServer > 0)
        emit finished(onServer);
}

QString UploadStatus::progressText(const QString &name, int percent) const
{
    const int done = m_uploaded + m_duplicates + m_failed;
    const int total = done + m_client->pendingUploadCount();
    if (total <= 1)
        return tr("Uploading %1… %2%").arg(name).arg(percent);
    return tr("Uploading %1 of %2… %3%").arg(done + 1).arg(total).arg(percent);
}

} // namespace Aurora
