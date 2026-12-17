#include "core/AppSettings.h"
#include "core/FolderSyncService.h"
#include "core/ImmichClient.h"
#include "core/ThemeManager.h"
#include "ui/pages/LibraryPage.h"
#include "ui/widgets/MediaTile.h"

#include <QBuffer>
#include <QClipboard>
#include <QMimeData>
#include <QDir>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

using namespace Aurora;

class BackgroundWorkTest final : public QObject {
    Q_OBJECT

    QTemporaryDir m_settings;
    QString m_original;
    QString m_profile;
    const QString m_server = QStringLiteral("http://127.0.0.1:1");

    void configure()
    {
        ImmichConnectionSettings connection;
        connection.serverUrl = m_server;
        connection.apiKey = QStringLiteral("test");
        AppSettings().saveImmichConnection(connection);
    }

    static ImmichAsset photo(int index)
    {
        ImmichAsset asset;
        asset.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        asset.type = QStringLiteral("IMAGE");
        asset.takenAt = QDate(2025, 6, 1).addDays(-index / 6).startOfDay();
        return asset;
    }

private slots:
    void initTestCase()
    {
        QVERIFY(m_settings.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        QStandardPaths::setTestModeEnabled(true);
        m_original = AppSettings::activeProfileId();
    }

    void init()
    {
        m_profile = AppSettings::createProfile(QStringLiteral("Background work"));
        QVERIFY(!QUuid(m_profile).isNull());
        QVERIFY(AppSettings::setActiveProfile(m_profile));
    }

    void cleanup()
    {
        QCOMPARE(AppSettings::activeProfileId(), m_profile);
        const auto data = AppSettings::profileDataDirectory();
        const auto cache = AppSettings::profileCacheDirectory();
        QVERIFY(AppSettings::setActiveProfile(m_original));
        QVERIFY(AppSettings::deleteProfile(m_profile));
        for (const auto &path : {data, cache}) {
            QVERIFY(path.endsWith(QStringLiteral("/profiles/") + m_profile));
            if (QDir(path).exists())
                QVERIFY(QDir(path).removeRecursively());
        }
    }

    void fullSizeCopyAppliesExifOrientation()
    {
        if (QGuiApplication::platformName() != "offscreen")
            QSKIP("Use the offscreen clipboard to avoid replacing user data.");
        configure();
        ThemeManager theme;
        theme.initialize();
        ImmichClient client;
        LibraryPage page(&theme, &client, nullptr);
        const auto asset = photo(0);
        QImage source(640, 320, QImage::Format_RGB32);
        source.fill(Qt::red);
        for (int y = 0; y < source.height(); ++y)
            for (int x = 320; x < source.width(); ++x)
                source.setPixelColor(x, y, Qt::blue);
        QByteArray jpeg;
        QBuffer buffer(&jpeg);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(source.save(&buffer, "JPEG"));
        buffer.close();
        page.copyAsset(asset);
        client.assetOriginalFetched(asset.id, jpeg, "image/jpeg");
        auto *clipboard = QGuiApplication::clipboard();
        QCOMPARE(clipboard->mimeData()->data("image/jpeg"), jpeg);

        // EXIF APP1 with a single orientation tag (6 = 90 degrees clockwise).
        jpeg.insert(2, QByteArray::fromHex(
            "ffe1002245786966000049492a0008000000010012010300010000000600000000000000"));
        page.copyAsset(asset);
        client.assetOriginalFetched(asset.id, jpeg, "image/jpeg");
        QVERIFY(!clipboard->mimeData()->hasFormat("image/jpeg"));
        const auto png = QImage::fromData(clipboard->mimeData()->data("image/png"));
        for (const auto &image : {clipboard->image(), png}) {
            QCOMPARE(image.size(), QSize(320, 640));
            QVERIFY(image.pixelColor(160, 80).red() > 200);
            QVERIFY(image.pixelColor(160, 560).blue() > 200);
        }
    }

    void previewBudgetCountsExistingFilesAndReplacements()
    {
        const QString dir = QStringLiteral("previews");
        ThumbnailCache(dir).writeDisk("one", "1234");
        ThumbnailCache cache(dir, 1024, 10);
        cache.writeDisk("two", "5678");
        cache.writeDisk("one", "abcdef");
        QCOMPARE(cache.readDisk("one"), QByteArray("abcdef"));
        QCOMPARE(cache.readDisk("two"), QByteArray("5678"));
        cache.writeDisk("three", "x");
        const auto total = cache.readDisk("one").size() + cache.readDisk("two").size()
                         + cache.readDisk("three").size();
        QVERIFY(total <= 10);
        QVERIFY(total > 0);
    }

    void cachedImagesAreDeliveredAsynchronously()
    {
        configure();
        const QString id = photo(0).id;
        QImage image(600, 400, QImage::Format_RGB32);
        image.fill(Qt::blue);
        QByteArray bytes;
        QBuffer buffer(&bytes);
        QVERIFY(buffer.open(QIODevice::WriteOnly));
        QVERIFY(image.save(&buffer, "PNG"));
        ThumbnailCache().writeDisk("person:" + id, bytes);
        ThumbnailCache().writeDisk(id, bytes);
        ImmichClient client;
        QSignalSpy people(&client, &ImmichClient::personThumbnailLoaded);
        QSignalSpy thumbs(&client, &ImmichClient::thumbnailLoaded);
        client.loadPersonThumbnail(id);
        client.loadPersonThumbnail(id);
        client.loadThumbnail(id, ImmichClient::ImageSource::CacheOnly);
        QVERIFY(people.isEmpty());
        QVERIFY(thumbs.isEmpty());
        QTRY_COMPARE(people.size(), 1);
        QTRY_COMPARE(thumbs.size(), 1);
        QCOMPARE(people.first().at(1).value<QPixmap>().width(), 256);
        QCOMPARE(thumbs.first().at(1).value<QPixmap>().width(), 256);
        QVERIFY(ThumbnailCache().readDisk(id).startsWith(QByteArray::fromHex("ffd8")));
    }

    void historyStaysCurrentAndWritesInOrder()
    {
        configure();
        const auto first = photo(0);
        const auto second = photo(1);
        {
            ImmichClient client;
            client.recordViewed(first);
            QCOMPARE(client.recentlyViewed().first().id, first.id);
            client.clearRecentlyViewed();
            QVERIFY(client.recentlyViewed().isEmpty());
            client.recordViewed(second);
            client.recordViewed(second);
            QCOMPARE(client.recentlyViewed().size(), 1);
        }
        OfflineStore store;
        const auto history = store.loadViewHistory(m_server);
        QCOMPARE(history.size(), 1);
        QCOMPARE(history.first().id, second.id);
        const auto stats = store.loadViewStats(m_server);
        QCOMPARE(stats.size(), 1);
        QCOMPARE(stats.value(second.id).viewedAt.size(), 2);
    }

    void prefetchIgnoresCancelledListing()
    {
        configure();
        const auto asset = photo(0);
        OfflineStore().saveLibrary(m_server, {asset});
        ThumbnailCache().writeDisk(asset.id, "cached");
        ImmichClient client;
        QSignalSpy finished(&client, &ImmichClient::thumbnailPrefetchFinished);
        client.prefetchAllThumbnails();
        QVERIFY(client.isPrefetchingThumbnails());
        client.cancelThumbnailPrefetch();
        client.prefetchAllThumbnails();
        QTRY_COMPARE(finished.size(), 2);
        QCOMPARE(finished.first().at(1).toInt(), 0);
        QCOMPARE(finished.last().at(1).toInt(), 1);
        QVERIFY(!client.isPrefetchingThumbnails());
    }

    void uploadQueueSurvivesShutdownWithoutDuplicates()
    {
        configure();
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QFile file(root.filePath("one.png"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("data");
        file.close();
        {
            ImmichClient client;
            client.uploadAssets({file.fileName(), file.fileName()});
            client.uploadAssets({file.fileName()});
            QCOMPARE(client.pendingUploadCount(), 1);
        }
        QCOMPARE(UploadQueueStore().load(), QStringList{file.fileName()});
    }

    void staleLibraryReadCannotReplaceNewerResults()
    {
        configure();
        OfflineStore().saveLibrary(m_server, {photo(0)});
        ImmichClient client;
        QSignalSpy results(&client, &ImmichClient::assetsLoaded);
        client.loadAssets();
        client.loadAssets();
        QVERIFY(results.isEmpty());
        QTRY_COMPARE(results.size(), 1);
        QVERIFY(results.first().last().toBool());
        client.clearCachedLibrary();
        client.loadAssets();
        QSignalSpy failures(&client, &ImmichClient::requestFailed);
        QTRY_VERIFY(!failures.isEmpty());
        QCOMPARE(results.size(), 1);
    }

    void folderChangesDiscardOldScansAndDeduplicateNestedRoots()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QVERIFY(QDir(root.path()).mkdir("nested"));
        QImage image(10, 5, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(root.filePath("one.png")));
        QVERIFY(image.save(root.filePath("nested/two.png")));
        ImmichClient client;
        FolderSyncService sync(&client);
        FolderSyncSettings settings;
        settings.enabled = true;
        settings.folders = {{root.path(), {}}, {root.filePath("nested"), {}}};
        sync.setSettings(settings);
        QVERIFY(sync.pendingLibraryAssets().isEmpty());
        QTRY_COMPARE(sync.pendingLibraryAssets().size(), 2);
        QSignalSpy changes(&sync, &FolderSyncService::pendingLibraryAssetsChanged);
        sync.scanNow();
        settings.folders.removeFirst();
        sync.setSettings(settings);
        sync.scanNow();
        QTRY_COMPARE(sync.pendingLibraryAssets().size(), 1);
        const auto asset = sync.pendingLibraryAssets().first();
        QCOMPARE(asset.fileName, QStringLiteral("two.png"));
        QCOMPARE(asset.aspectRatio, 2.0);
        changes.clear();
        for (int i = 0; i < 10; ++i)
            client.uploadProgress(asset.localPath, i, 10);
        QVERIFY(changes.isEmpty());
        client.assetUploaded(asset.localPath, photo(1).id, false);
        QVERIFY(sync.pendingLibraryAssets().isEmpty());
        QVERIFY(image.save(root.filePath("nested/three.png")));
        sync.scanNow();
        QTRY_COMPARE(sync.pendingLibraryAssets().size(), 1);
        QCOMPARE(sync.pendingLibraryAssets().first().fileName, QStringLiteral("three.png"));
        settings.enabled = false;
        sync.setSettings(settings);
        QVERIFY(sync.pendingLibraryAssets().isEmpty());
        QCOMPARE(sync.uiStatus(), FolderSyncUiStatus::Disabled);
    }

    void localThumbnailLoadsAndStableFileUploadsOnce()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        QImage image(120, 80, QImage::Format_RGB32);
        image.fill(Qt::green);
        QVERIFY(image.save(root.filePath("local.png")));
        FolderSyncSettings settings;
        settings.enabled = true;
        settings.folders = {{root.path(), {}}};
        AppSettings().saveFolderSync(settings);
        {
            ThemeManager theme;
            theme.initialize();
            ImmichClient client;
            FolderSyncService sync(&client);
            LibraryPage page(&theme, &client, &sync);
            page.resize(1050, 700);
            page.show();
            QTRY_VERIFY(page.findChild<MediaTile *>());
            QTRY_VERIFY(page.findChild<MediaTile *>()->hasThumbnail());
        }

        int uploads = 0;
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [&, socket, data = QByteArray()]() mutable {
                data += socket->readAll();
                const auto end = data.indexOf("\r\n\r\n");
                if (end < 0)
                    return;
                const auto headers = data.left(end).toLower();
                const QByteArray field = "content-length: ";
                const auto length = headers.indexOf(field);
                if (length >= 0) {
                    const auto bytes = headers.mid(length + field.size()).split('\r').first().toInt();
                    if (data.size() - end - 4 < bytes)
                        return;
                }
                QByteArray response = "{}";
                if (headers.startsWith("get /api/server/ping "))
                    response = R"({"res":"pong"})";
                if (headers.startsWith("post /api/assets ")) {
                    ++uploads;
                    response = R"({"id":"test-upload","status":"created"})";
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nConnection: close\r\n"
                              "Content-Length: " + QByteArray::number(response.size()) + "\r\n\r\n" + response);
                socket->disconnectFromHost();
            });
        });
        ImmichConnectionSettings connection;
        connection.serverUrl = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        connection.apiKey = QStringLiteral("test");
        AppSettings().saveImmichConnection(connection);
        {
            ImmichClient client;
            FolderSyncService sync(&client);
            QTRY_VERIFY(client.isOnline());
            QTRY_COMPARE(sync.pendingLibraryAssets().size(), 1);
            QCOMPARE(uploads, 0);
            sync.scanNow();
            sync.scanNow();
            QTRY_COMPARE(uploads, 1);
            QTRY_VERIFY(sync.pendingLibraryAssets().isEmpty());
            QCOMPARE(sync.uiStatus(), FolderSyncUiStatus::Saved);
        }
        QVERIFY(UploadQueueStore().load().isEmpty());
        // A new service must see the fingerprint saved during teardown.
        ImmichClient client;
        FolderSyncService sync(&client);
        QVERIFY(image.save(root.filePath("new.png")));
        sync.scanNow();
        QTRY_COMPARE(sync.pendingLibraryAssets().size(), 1);
        QCOMPARE(sync.pendingLibraryAssets().first().fileName, QStringLiteral("new.png"));
        QCOMPARE(uploads, 1);
    }

    void timelineShowsOnlyNearbyRows()
    {
        ThemeManager theme;
        theme.initialize();
        ImmichClient client;
        LibraryPage page(&theme, &client, nullptr);
        page.resize(1050, 700);
        page.show();
        QList<ImmichAsset> assets;
        for (int i = 0; i < 300; ++i)
            assets.append(photo(i));
        client.assetsLoaded(assets, {}, {}, true);
        auto *scroll = page.findChild<QScrollArea *>("libraryScroll");
        QVERIFY(scroll);
        QTRY_COMPARE(page.findChildren<MediaTile *>().size(), assets.size());
        const auto tiles = page.findChildren<MediaTile *>();
        auto *first = tiles.first();
        auto *last = tiles.last();
        QTRY_VERIFY(first->isVisible());
        QVERIFY(!last->isVisible());
        auto *bar = scroll->verticalScrollBar();
        bar->setValue(bar->maximum());
        QTRY_VERIFY(last->isVisible());
        QVERIFY(!first->isVisible());
        client.thumbnailLoaded(first->asset().id, QPixmap(32, 32));
        QVERIFY(!first->hasThumbnail());
        page.setCompactGrid(true);
        bar->setValue(0);
        QTRY_VERIFY(first->isVisible());
        QVERIFY(!last->isVisible());
        client.assetsDeleted({first->asset().id}, false);
        QTRY_COMPARE(page.findChildren<MediaTile *>().size(), assets.size() - 1);
        bar->setValue(bar->maximum());
        QTRY_VERIFY(last->isVisible());
        QPointer<MediaTile> old = last;
        const auto replacement = photo(0);
        client.assetsLoaded({replacement}, {}, {}, true);
        QVERIFY(!old || !old->isVisible());
        QTRY_VERIFY(old.isNull());
        QTRY_COMPARE(page.findChildren<MediaTile *>().size(), 1);
        auto *current = page.findChild<MediaTile *>();
        QCOMPARE(current->asset().id, replacement.id);
        QTRY_VERIFY(current->isVisible());
    }
};

QTEST_MAIN(BackgroundWorkTest)
#include "BackgroundWorkTest.moc"
