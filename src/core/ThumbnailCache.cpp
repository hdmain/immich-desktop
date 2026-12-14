#include "core/AppSettings.h"
#include "core/ThumbnailCache.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace Aurora {

ThumbnailCache::ThumbnailCache(const QString &subdirectory, int memoryBudgetKb,
                               qint64 maxDiskBytes)
    : m_directory(AppSettings::profileCacheDirectory() +
                  u'/' + subdirectory)
    , m_maxDiskBytes(maxDiskBytes)
{
    // Keep only a small viewport-sized working set in RAM. The full cache lives
    // on disk and is decoded again when an item returns to the viewport.
    m_memory.setMaxCost(memoryBudgetKb);
    QDir().mkpath(m_directory);
}

QString ThumbnailCache::directory() const
{
    return m_directory;
}

QString ThumbnailCache::filePath(const QString &assetId) const
{
    const QByteArray hash =
        QCryptographicHash::hash(assetId.toUtf8(), QCryptographicHash::Sha1).toHex();
    return m_directory + u'/' + QString::fromLatin1(hash) + QStringLiteral(".bin");
}

QPixmap ThumbnailCache::memoryPixmap(const QString &assetId) const
{
    if (const QPixmap *pixmap = m_memory.object(assetId))
        return *pixmap;
    return {};
}

QByteArray ThumbnailCache::readDisk(const QString &assetId) const
{
    QMutexLocker lock(&m_diskMutex);
    QFile file(filePath(assetId));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

bool ThumbnailCache::hasDisk(const QString &assetId) const
{
    QMutexLocker lock(&m_diskMutex);
    return QFileInfo::exists(filePath(assetId));
}

void ThumbnailCache::storeMemory(const QString &assetId, const QPixmap &pixmap)
{
    if (assetId.isEmpty() || pixmap.isNull())
        return;

    const int costKb = qMax(1, pixmap.width() * pixmap.height() *
                                   qMax(1, pixmap.depth()) / 8 / 1024);
    m_memory.insert(assetId, new QPixmap(pixmap), costKb);
}

void ThumbnailCache::writeDisk(const QString &assetId, const QByteArray &bytes)
{
    if (assetId.isEmpty() || bytes.isEmpty())
        return;

    QMutexLocker lock(&m_diskMutex);
    const QString path = filePath(assetId);
    const qint64 previousSize = m_diskBytes >= 0 ? QFileInfo(path).size() : 0;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    if (file.write(bytes) != bytes.size()) {
        file.cancelWriting();
        return;
    }
    if (!file.commit() || m_maxDiskBytes <= 0)
        return;

    // Count once on first use, then account for overwrites without walking the
    // whole directory for every tile. A trim also reconciles external removals.
    if (m_diskBytes >= 0)
        m_diskBytes += bytes.size() - previousSize;
    if (m_diskBytes < 0 || m_diskBytes > m_maxDiskBytes)
        trimDiskLocked();
}

void ThumbnailCache::clearMemory()
{
    m_memory.clear();
}

void ThumbnailCache::trimDiskLocked()
{
    QDir dir(m_directory);
    QFileInfoList entries = dir.entryInfoList(QDir::Files, QDir::NoSort);

    m_diskBytes = 0;
    for (const QFileInfo &info : entries)
        m_diskBytes += info.size();
    if (m_diskBytes <= m_maxDiskBytes)
        return;

    std::sort(entries.begin(), entries.end(), [](const QFileInfo &a, const QFileInfo &b) {
        return a.lastModified() < b.lastModified();
    });
    // Leave room for another batch before the next scan.
    const qint64 target = m_maxDiskBytes - m_maxDiskBytes / 20;
    for (const QFileInfo &info : entries) {
        if (m_diskBytes <= target)
            break;
        if (QFile::remove(info.absoluteFilePath()))
            m_diskBytes -= info.size();
    }
}

} // namespace Aurora
