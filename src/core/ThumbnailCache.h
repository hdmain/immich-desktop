#pragma once

#include <QByteArray>
#include <QCache>
#include <QMutex>
#include <QPixmap>
#include <QString>

namespace Aurora {

class ThumbnailCache final {
public:
    // subdirectory: cache namespace under the app cache dir (keeps unrelated
    // image variants, e.g. thumbnails vs previews, from colliding by asset id).
    // maxDiskBytes: 0 means unbounded (existing thumbnail cache behavior);
    // a positive value enables oldest-first trimming when the limit is reached.
    // memoryBudgetKb defaults keep only a small viewport working set in RAM;
    // disk is the durable cache.
    explicit ThumbnailCache(const QString &subdirectory = QStringLiteral("thumbnails"),
                            int memoryBudgetKb = 8 * 1024, qint64 maxDiskBytes = 0);

    // Only the GUI thread handles pixmaps. Disk I/O runs on the image workers.
    QPixmap memoryPixmap(const QString &assetId) const;
    void storeMemory(const QString &assetId, const QPixmap &pixmap);
    void clearMemory();

    QByteArray readDisk(const QString &assetId) const;
    bool hasDisk(const QString &assetId) const;
    void writeDisk(const QString &assetId, const QByteArray &bytes);

    QString directory() const;

private:
    QString filePath(const QString &assetId) const;
    void trimDiskLocked();

    mutable QMutex m_diskMutex;
    mutable QCache<QString, QPixmap> m_memory;
    QString m_directory;
    qint64 m_maxDiskBytes = 0;
    qint64 m_diskBytes = -1;
};

} // namespace Aurora
