#include "core/AppSettings.h"
#include "core/OfflineStore.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHash>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>

namespace Aurora {
namespace {

QJsonObject assetToJson(const ImmichAsset &asset)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), asset.id);
    object.insert(QStringLiteral("type"), asset.type);
    object.insert(QStringLiteral("fileName"), asset.fileName);
    object.insert(QStringLiteral("duration"), asset.duration);
    object.insert(QStringLiteral("favorite"), asset.favorite);
    object.insert(QStringLiteral("aspectRatio"), asset.aspectRatio);
    if (asset.takenAt.isValid())
        object.insert(QStringLiteral("takenAt"), asset.takenAt.toString(Qt::ISODate));
    if (asset.addedAt.isValid())
        object.insert(QStringLiteral("addedAt"), asset.addedAt.toString(Qt::ISODate));
    return object;
}

ImmichAsset assetFromJson(const QJsonObject &object)
{
    ImmichAsset asset;
    asset.id = object.value(QStringLiteral("id")).toString();
    asset.type = object.value(QStringLiteral("type")).toString();
    asset.fileName = object.value(QStringLiteral("fileName")).toString();
    asset.duration = object.value(QStringLiteral("duration")).toString();
    asset.favorite = object.value(QStringLiteral("favorite")).toBool();
    asset.aspectRatio = object.value(QStringLiteral("aspectRatio")).toDouble(1.0);
    asset.takenAt = QDateTime::fromString(
        object.value(QStringLiteral("takenAt")).toString(), Qt::ISODate);
    asset.addedAt = QDateTime::fromString(
        object.value(QStringLiteral("addedAt")).toString(), Qt::ISODate);
    return asset;
}

bool writeJsonFile(const QString &path, const QJsonObject &object)
{
    QFileInfo info(path);
    QDir().mkpath(info.absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    const QByteArray payload = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QJsonObject readJsonFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

} // namespace

OfflineStore::OfflineStore()
    : m_directory(AppSettings::profileCacheDirectory() +
                  QStringLiteral("/offline"))
{
    QDir().mkpath(m_directory);
}

// Kept with the profile's data rather than its cache: it's history, not a copy
// of something the server has.
QString OfflineStore::viewHistoryPath(const QString &serverUrl) const
{
    return AppSettings::profileDataDirectory() + QStringLiteral("/history/") +
           serverKey(serverUrl) + QStringLiteral("-viewed.json");
}

void OfflineStore::saveViewHistory(const QString &serverUrl, const QList<ImmichAsset> &assets)
{
    QJsonArray items;
    for (const ImmichAsset &asset : assets)
        items.append(assetToJson(asset));
    writeJsonFile(viewHistoryPath(serverUrl), {{QStringLiteral("assets"), items}});
}

QString OfflineStore::viewStatsPath(const QString &serverUrl) const
{
    return AppSettings::profileDataDirectory() + QStringLiteral("/history/") +
           serverKey(serverUrl) + QStringLiteral("-views.json");
}

void OfflineStore::saveViewStats(const QString &serverUrl,
                                 const QHash<QString, AssetViewStats> &stats)
{
    QJsonArray items;
    for (const AssetViewStats &entry : stats) {
        QJsonArray views;
        for (const qint64 seconds : entry.viewedAt)
            views.append(seconds);
        items.append(QJsonObject{{QStringLiteral("asset"), assetToJson(entry.asset)},
                                 {QStringLiteral("views"), views}});
    }
    writeJsonFile(viewStatsPath(serverUrl), {{QStringLiteral("assets"), items}});
}

QHash<QString, AssetViewStats> OfflineStore::loadViewStats(const QString &serverUrl) const
{
    QHash<QString, AssetViewStats> stats;
    const QJsonArray items =
        readJsonFile(viewStatsPath(serverUrl)).value(QStringLiteral("assets")).toArray();
    for (const QJsonValue &value : items) {
        const QJsonObject object = value.toObject();
        AssetViewStats entry;
        entry.asset = assetFromJson(object.value(QStringLiteral("asset")).toObject());
        for (const QJsonValue &seconds : object.value(QStringLiteral("views")).toArray())
            entry.viewedAt.append(qint64(seconds.toDouble()));
        if (!entry.asset.id.isEmpty())
            stats.insert(entry.asset.id, entry);
    }
    return stats;
}

QList<ImmichAsset> OfflineStore::loadViewHistory(const QString &serverUrl) const
{
    QList<ImmichAsset> assets;
    const QJsonArray items =
        readJsonFile(viewHistoryPath(serverUrl)).value(QStringLiteral("assets")).toArray();
    for (const QJsonValue &value : items) {
        const ImmichAsset asset = assetFromJson(value.toObject());
        if (!asset.id.isEmpty())
            assets.append(asset);
    }
    return assets;
}

QString OfflineStore::directory() const
{
    return m_directory;
}

QString OfflineStore::serverKey(const QString &serverUrl)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(serverUrl.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString OfflineStore::libraryPath(const QString &serverUrl) const
{
    return m_directory + u'/' + serverKey(serverUrl) + QStringLiteral("-library.json");
}

QString OfflineStore::explorePath(const QString &serverUrl) const
{
    return m_directory + u'/' + serverKey(serverUrl) + QStringLiteral("-explore.json");
}

void OfflineStore::saveLibrary(const QString &serverUrl, const QList<ImmichAsset> &assets,
                               const QString &query)
{
    if (serverUrl.isEmpty())
        return;

    QJsonArray items;
    for (const ImmichAsset &asset : assets)
        items.append(assetToJson(asset));

    QJsonObject root;
    root.insert(QStringLiteral("serverUrl"), serverUrl);
    root.insert(QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QStringLiteral("query"), query);
    root.insert(QStringLiteral("assets"), items);
    const QMutexLocker lock(&m_libraryMutex);
    writeJsonFile(libraryPath(serverUrl), root);
}

void OfflineStore::mergeLibrary(const QString &serverUrl, const QList<ImmichAsset> &assets)
{
    const QMutexLocker lock(&m_libraryMutex);
    QList<ImmichAsset> existing;
    QString query;
    const QJsonObject root = readJsonFile(libraryPath(serverUrl));
    if (!root.isEmpty()) {
        query = root.value(QStringLiteral("query")).toString();
        const QJsonArray items = root.value(QStringLiteral("assets")).toArray();
        existing.reserve(items.size() + assets.size());
        for (const QJsonValue &value : items) {
            ImmichAsset asset = assetFromJson(value.toObject());
            if (!asset.id.isEmpty())
                existing.append(asset);
        }
    }
    QHash<QString, int> indexById;
    indexById.reserve(existing.size() + assets.size());
    for (int i = 0; i < existing.size(); ++i)
        indexById.insert(existing.at(i).id, i);
    for (const ImmichAsset &asset : assets) {
        if (asset.id.isEmpty())
            continue;
        const auto it = indexById.constFind(asset.id);
        if (it != indexById.cend())
            existing[*it] = asset;
        else {
            indexById.insert(asset.id, existing.size());
            existing.append(asset);
        }
    }

    QJsonArray items;
    for (const ImmichAsset &asset : existing)
        items.append(assetToJson(asset));
    QJsonObject out;
    out.insert(QStringLiteral("serverUrl"), serverUrl);
    out.insert(QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    out.insert(QStringLiteral("query"), query);
    out.insert(QStringLiteral("assets"), items);
    writeJsonFile(libraryPath(serverUrl), out);
}

bool OfflineStore::loadLibrary(const QString &serverUrl, QList<ImmichAsset> *assets,
                               QString *query) const
{
    if (!assets || serverUrl.isEmpty())
        return false;
    const QMutexLocker lock(&m_libraryMutex);
    const QJsonObject root = readJsonFile(libraryPath(serverUrl));
    if (root.isEmpty())
        return false;
    if (query)
        *query = root.value(QStringLiteral("query")).toString();
    assets->clear();
    const QJsonArray items = root.value(QStringLiteral("assets")).toArray();
    assets->reserve(items.size());
    for (const QJsonValue &value : items) {
        ImmichAsset asset = assetFromJson(value.toObject());
        if (!asset.id.isEmpty())
            assets->append(asset);
    }
    return !assets->isEmpty();
}

void OfflineStore::saveExplore(const QString &serverUrl, const ImmichExploreData &data)
{
    if (serverUrl.isEmpty())
        return;

    QJsonArray people;
    for (const ImmichPerson &person : data.people) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), person.id);
        object.insert(QStringLiteral("name"), person.name);
        object.insert(QStringLiteral("favorite"), person.favorite);
        object.insert(QStringLiteral("hidden"), person.hidden);
        people.append(object);
    }

    QJsonArray places;
    for (const ImmichPlace &place : data.places) {
        QJsonObject object;
        object.insert(QStringLiteral("city"), place.city);
        object.insert(QStringLiteral("sampleAsset"), assetToJson(place.sampleAsset));
        places.append(object);
    }

    QJsonArray recent;
    for (const ImmichAsset &asset : data.recentAssets)
        recent.append(assetToJson(asset));

    QJsonObject root;
    root.insert(QStringLiteral("serverUrl"), serverUrl);
    root.insert(QStringLiteral("savedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
    root.insert(QStringLiteral("people"), people);
    root.insert(QStringLiteral("places"), places);
    root.insert(QStringLiteral("recentAssets"), recent);
    writeJsonFile(explorePath(serverUrl), root);
}

bool OfflineStore::loadExplore(const QString &serverUrl, ImmichExploreData *data) const
{
    if (!data || serverUrl.isEmpty())
        return false;
    const QJsonObject root = readJsonFile(explorePath(serverUrl));
    if (root.isEmpty())
        return false;

    data->people.clear();
    data->places.clear();
    data->recentAssets.clear();

    for (const QJsonValue &value : root.value(QStringLiteral("people")).toArray()) {
        const QJsonObject object = value.toObject();
        ImmichPerson person;
        person.id = object.value(QStringLiteral("id")).toString();
        person.name = object.value(QStringLiteral("name")).toString();
        person.favorite = object.value(QStringLiteral("favorite")).toBool();
        person.hidden = object.value(QStringLiteral("hidden")).toBool();
        if (!person.id.isEmpty())
            data->people.append(person);
    }
    for (const QJsonValue &value : root.value(QStringLiteral("places")).toArray()) {
        const QJsonObject object = value.toObject();
        ImmichPlace place;
        place.city = object.value(QStringLiteral("city")).toString();
        place.sampleAsset =
            assetFromJson(object.value(QStringLiteral("sampleAsset")).toObject());
        if (!place.city.isEmpty())
            data->places.append(place);
    }
    for (const QJsonValue &value : root.value(QStringLiteral("recentAssets")).toArray()) {
        ImmichAsset asset = assetFromJson(value.toObject());
        if (!asset.id.isEmpty())
            data->recentAssets.append(asset);
    }
    return !data->people.isEmpty() || !data->places.isEmpty() || !data->recentAssets.isEmpty();
}

} // namespace Aurora
