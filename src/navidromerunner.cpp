#include "navidromerunner.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocalSocket>
#include <QTextStream>
#include <QEventLoop>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QIcon>
#include <QObject>
#include <QPixmap>
#include <QProcess>
#include <algorithm>
#include <functional>
#include <memory>
#include <QSet>
#include <QTimer>
#include <QUuid>
#include <QUrlQuery>

#include <KConfigGroup>
#include <KLocalizedString>

namespace
{
// Accepts "https://host", "https://host/" and "https://host/rest" alike.
QString normalizeBaseUrl(QString url)
{
    url = url.trimmed();
    while (url.endsWith(QLatin1Char('/'))) {
        url.chop(1);
    }
    if (url.endsWith(QStringLiteral("/rest"))) {
        url.chop(5);
        while (url.endsWith(QLatin1Char('/'))) {
            url.chop(1);
        }
    }
    return url;
}

QString envOr(const char *envVar, const QString &configValue)
{
    const QString fromEnv = qEnvironmentVariable(envVar);
    return fromEnv.isEmpty() ? configValue : fromEnv;
}

// Writes an .m3u playlist with #EXTINF titles so players show
// "Artist - Title" instead of raw stream URLs. Returns path, or empty on error.
QString writeM3u(const QList<NavidromeTrack> &tracks, const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        return {};
    }
    QTextStream out(&file);
    out << "#EXTM3U\n";
    for (const NavidromeTrack &track : tracks) {
        QString label = track.title;
        if (!track.artist.isEmpty() && !track.title.isEmpty()) {
            label = QStringLiteral("%1 - %2").arg(track.artist, track.title);
        } else if (label.isEmpty()) {
            label = track.artist.isEmpty() ? track.url : track.artist;
        }
        label.replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
        out << QStringLiteral("#EXTINF:%1,%2\n").arg(track.duration >= 0 ? QString::number(track.duration) : QStringLiteral("-1"), label);
        out << track.url << '\n';
    }
    file.close();
    return path;
}

// Removes tracks whose album has fewer than minSongs songs, by fetching
// getAlbum for each distinct album id in parallel (bounded wait). Tracks
// whose album size is unknown (no album id / fetch failed) are kept.
// Blocks in a nested event loop; call from a reply handler.
void filterShortAlbumTracks(QList<NavidromeTrack> &tracks, QNetworkAccessManager *networkManager, const std::function<QUrl(const QString &)> &urlForAlbumId, int minSongs)
{
    if (minSongs <= 0) {
        return;
    }
    QSet<QString> albumIds;
    for (const NavidromeTrack &track : tracks) {
        if (!track.albumId.isEmpty()) {
            albumIds.insert(track.albumId);
        }
    }
    if (albumIds.isEmpty()) {
        return;
    }
    QHash<QString, int> sizes;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    int pending = albumIds.size();
    for (const QString &albumId : albumIds) {
        QNetworkRequest request(urlForAlbumId(albumId));
        request.setTransferTimeout(2500);
        request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));
        QNetworkReply *reply = networkManager->get(request);
        QObject::connect(reply, &QNetworkReply::finished, reply, [reply, albumId, &sizes, &loop, &pending]() {
            if (reply->error() == QNetworkReply::NoError) {
                const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
                const QJsonObject album = document.object().value(QStringLiteral("subsonic-response")).toObject().value(QStringLiteral("album")).toObject();
                const int songCount = album.value(QStringLiteral("songCount")).toInt();
                if (songCount > 0) {
                    sizes.insert(albumId, songCount);
                }
            }
            if (--pending <= 0) {
                loop.quit();
            }
        });
    }
    loop.exec();

    tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [&sizes, minSongs](const NavidromeTrack &track) {
                     const auto it = sizes.constFind(track.albumId);
                     return it != sizes.constEnd() && it.value() < minSongs;
                 }),
                 tracks.end());
}

QString formatDuration(int totalSeconds)
{
    if (totalSeconds <= 0) {
        return {};
    }
    const int minutes = totalSeconds / 60;
    const int seconds = totalSeconds % 60;
    return QStringLiteral("%1:%2").arg(minutes).arg(seconds, 2, 10, QLatin1Char('0'));
}
}

NavidromeRunner::NavidromeRunner(QObject *parent, const KPluginMetaData &metaData)
    : KRunner::AbstractRunner(parent, metaData)
    , m_copyAction(QStringLiteral("copy-stream-url"), QStringLiteral("edit-copy"), i18nc("Action to copy the song's stream URL", "Copy Stream URL"))
    , m_copyCollectionAction(QStringLiteral("copy-stream-url"), QStringLiteral("edit-copy"), i18nc("Action to copy all stream URLs of an album/playlist", "Copy Stream URLs"))
{
}

void NavidromeRunner::reloadConfiguration()
{
    const KConfigGroup group = config();

    m_config.baseUrl = normalizeBaseUrl(envOr("NAVIDROME_URL", group.readEntry("ServerUrl", QString())));
    m_config.username = envOr("NAVIDROME_USERNAME", group.readEntry("Username", QString()));
    m_config.password = envOr("NAVIDROME_PASSWORD", group.readEntry("Password", QString()));
    m_config.triggerWord = envOr("NAVIDROME_TRIGGER", group.readEntry("TriggerWord", QStringLiteral("music"))).trimmed().toLower();
    if (m_config.triggerWord.isEmpty()) {
        m_config.triggerWord = QStringLiteral("music");
    }
    m_config.playerCommand = group.readEntry("PlayerCommand", QString()).trimmed();
    m_config.scrobble = group.readEntry("Scrobble", true);
    m_config.radioEnabled = group.readEntry("RadioEnabled", true);
    m_config.radioCount = qBound(0, group.readEntry("RadioCount", 10), 50);
    m_config.radioSeedType = qBound(0, group.readEntry("RadioSeedType", 0), 2);
    m_config.coverArtEnabled = group.readEntry("CoverArtEnabled", true);
    m_config.radioMinAlbumSongs = qBound(0, group.readEntry("RadioMinAlbumSongs", 5), 50);
    m_config.maxResults = qBound(1, group.readEntry("MaxResults", 10), 50);

    // Subsonic token auth: token = md5(password + salt). A fresh salt per
    // reload keeps passwords out of request URLs.
    m_config.salt = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_config.token = QString::fromLatin1(QCryptographicHash::hash((m_config.password + m_config.salt).toUtf8(), QCryptographicHash::Md5).toHex());

    const QString &trigger = m_config.triggerWord;
    setSyntaxes({
        KRunner::RunnerSyntax(QStringLiteral("%1 :q:").arg(trigger),
                              i18n("Search songs, albums, artists and playlists on your Navidrome server")),
        KRunner::RunnerSyntax(QStringLiteral("%1s :q:").arg(trigger), i18n("Search songs only")),
        KRunner::RunnerSyntax(QStringLiteral("%1l :q:").arg(trigger), i18n("Search albums only")),
        KRunner::RunnerSyntax(QStringLiteral("%1a :q:").arg(trigger), i18n("Search artists only")),
        KRunner::RunnerSyntax(QStringLiteral("%1r :q:").arg(trigger), i18n("Search and start radio from the result")),
        KRunner::RunnerSyntax(QStringLiteral("%1sr :q:").arg(trigger), i18n("Search songs and start song radio")),
        KRunner::RunnerSyntax(QStringLiteral("%1lr :q:").arg(trigger), i18n("Search albums and start album radio")),
        KRunner::RunnerSyntax(QStringLiteral("%1ar :q:").arg(trigger), i18n("Search artists and start artist radio")),
        KRunner::RunnerSyntax(QStringLiteral("%1p :q:").arg(trigger), i18n("Search playlists only")),
        KRunner::RunnerSyntax(QStringLiteral("%1pr :q:").arg(trigger), i18n("Search playlists and start playlist radio")),
        KRunner::RunnerSyntax(QStringLiteral("navidrome :q:"),
                              i18n("Search songs, albums, artists and playlists on your Navidrome server")),
    });
}

QUrl NavidromeRunner::buildRestUrl(const QString &endpoint, const QList<QPair<QString, QString>> &extraParams, bool json) const
{
    QUrl url(QStringLiteral("%1/rest/%2").arg(m_config.baseUrl, endpoint));

    QUrlQuery query;
    query.addQueryItem(QStringLiteral("u"), m_config.username);
    query.addQueryItem(QStringLiteral("t"), m_config.token);
    query.addQueryItem(QStringLiteral("s"), m_config.salt);
    query.addQueryItem(QStringLiteral("v"), QStringLiteral("1.16.1"));
    query.addQueryItem(QStringLiteral("c"), QStringLiteral("krunner-navidrome"));
    if (json) {
        query.addQueryItem(QStringLiteral("f"), QStringLiteral("json"));
    }
    for (const auto &[key, value] : extraParams) {
        query.addQueryItem(key, value);
    }
    url.setQuery(query);
    return url;
}

QString NavidromeRunner::streamUrlForId(const QString &songId) const
{
    return buildRestUrl(QStringLiteral("stream.view"), {{QStringLiteral("id"), songId}}, false).toString();
}

void NavidromeRunner::match(KRunner::RunnerContext &context)
{
    const QString query = context.query().trimmed();

    // Trigger word X (configured, default "music"; "navidrome" is an alias)
    // with optional suffixes: Xa artist, Xl album, Xs song, Xp playlist,
    // Xr radio (all), Xar artist radio, Xlr album radio, Xsr song radio,
    // Xpr playlist radio. Bare X shows songs, albums, artists and
    // playlists with standard playback.
    enum class Mode { StandardAll, Song, Album, Artist, Playlist, RadioAll, SongRadio, AlbumRadio, ArtistRadio, PlaylistRadio };
    Mode mode = Mode::StandardAll;

    QString term;
    if (context.singleRunnerQueryMode()) {
        term = query;
    } else {
        const QStringList bases = {m_config.triggerWord, QStringLiteral("navidrome")};
        const struct {
            const char *suffix;
            Mode mode;
        } candidates[] = {
            {"ar", Mode::ArtistRadio},
            {"lr", Mode::AlbumRadio},
            {"sr", Mode::SongRadio},
            {"pr", Mode::PlaylistRadio},
            {"r", Mode::RadioAll},
            {"a", Mode::Artist},
            {"l", Mode::Album},
            {"s", Mode::Song},
            {"p", Mode::Playlist},
            {"", Mode::StandardAll},
        };
        bool matched = false;
        for (const QString &base : bases) {
            for (const auto &candidate : candidates) {
                const QString trigger = base + QLatin1String(candidate.suffix);
                if (query.compare(trigger, Qt::CaseInsensitive) == 0) {
                    matched = true;
                    mode = candidate.mode;
                    term.clear();
                    break;
                }
                if (query.startsWith(trigger + QLatin1Char(' '), Qt::CaseInsensitive)) {
                    matched = true;
                    mode = candidate.mode;
                    term = query.mid(trigger.size() + 1).trimmed();
                    break;
                }
            }
            if (matched) {
                break;
            }
        }
        if (!matched) {
            return;
        }
    }
    const bool radioMode = mode == Mode::RadioAll || mode == Mode::SongRadio || mode == Mode::AlbumRadio || mode == Mode::ArtistRadio || mode == Mode::PlaylistRadio;
    const bool showSongs = mode == Mode::StandardAll || mode == Mode::RadioAll || mode == Mode::Song || mode == Mode::SongRadio;
    const bool showAlbums = mode == Mode::StandardAll || mode == Mode::RadioAll || mode == Mode::Album || mode == Mode::AlbumRadio;
    const bool showArtists = mode == Mode::StandardAll || mode == Mode::RadioAll || mode == Mode::Artist || mode == Mode::ArtistRadio;
    const bool showPlaylists = mode == Mode::StandardAll || mode == Mode::RadioAll || mode == Mode::Playlist || mode == Mode::PlaylistRadio;
    if (term.size() < 2) {
        return;
    }

    if (!m_config.isConfigured()) {
        KRunner::QueryMatch match(this);
        match.setIconName(QStringLiteral("audio-x-generic"));
        match.setText(i18n("Navidrome is not configured"));
        match.setSubtext(i18n("Set your server URL and credentials in the runner settings"));
        match.setEnabled(false);
        context.addMatch(match);
        return;
    }

    // search3.view is the OpenSubsonic variant of search2 that also
    // returns playlists; Navidrome supports it.
    const auto countFor = [this](bool show) {
        return QString::number(show ? m_config.maxResults : 0);
    };
    const QUrl url = buildRestUrl(QStringLiteral("search3.view"),
                                  {
                                      {QStringLiteral("query"), term},
                                      {QStringLiteral("songCount"), countFor(showSongs)},
                                      {QStringLiteral("albumCount"), countFor(showAlbums)},
                                      {QStringLiteral("artistCount"), countFor(showArtists)},
                                      {QStringLiteral("playlistCount"), countFor(showPlaylists)},
                                  },
                                  true);

    QNetworkRequest request(url);
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));

    // All matches must be added before match() returns, so spin a local event
    // loop until the reply (or a timeout) arrives.
    QNetworkAccessManager networkManager;
    QEventLoop loop;
    QTimer::singleShot(6000, &loop, &QEventLoop::quit);

    QList<KRunner::QueryMatch> matches;
    QList<QString> coverArtIds; // parallel to matches; empty = keep thematic icon
    QNetworkReply *reply = networkManager.get(request);
    connect(reply, &QNetworkReply::finished, reply, [this, reply, &matches, &coverArtIds, &loop, radioMode, showSongs, showAlbums, showArtists, showPlaylists]() {
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Navidrome search request failed:" << reply->errorString();
            loop.quit();
            return;
        }

        const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
        const QJsonObject root = document.object().value(QStringLiteral("subsonic-response")).toObject();
        if (root.value(QStringLiteral("status")).toString() != QStringLiteral("ok")) {
            const QJsonObject error = root.value(QStringLiteral("error")).toObject();
            qWarning() << "Navidrome error" << error.value(QStringLiteral("code")).toInt() << ":"
                                           << error.value(QStringLiteral("message")).toString();
            loop.quit();
            return;
        }

        const QJsonObject resultObject = root.contains(QStringLiteral("searchResult3")) ? root.value(QStringLiteral("searchResult3")).toObject()
                                                                                       : root.value(QStringLiteral("searchResult2")).toObject();
        const QJsonArray songs = resultObject.value(QStringLiteral("song")).toArray();
        matches.reserve(songs.size());
        qreal relevance = 0.9;
        for (const QJsonValue &value : songs) {
            if (!showSongs) {
                break;
            }
            const QJsonObject song = value.toObject();
            const QString title = song.value(QStringLiteral("title")).toString();
            const QString id = song.value(QStringLiteral("id")).toString();
            if (title.isEmpty() || id.isEmpty()) {
                continue;
            }

            QStringList details;
            const QString artist = song.value(QStringLiteral("artist")).toString();
            if (!artist.isEmpty()) {
                details << artist;
            }
            const QString album = song.value(QStringLiteral("album")).toString();
            if (!album.isEmpty()) {
                details << album;
            }
            const int year = song.value(QStringLiteral("year")).toInt();
            if (year > 0) {
                details << QString::number(year);
            }
            const QString duration = formatDuration(song.value(QStringLiteral("duration")).toInt());
            if (!duration.isEmpty()) {
                details << duration;
            }

            const QString streamUrl = streamUrlForId(id);

            KRunner::QueryMatch match(this);
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::Moderate);
            match.setRelevance(relevance);
            relevance = qMax(0.5, relevance - 0.05);
            match.setIconName(QStringLiteral("audio-x-generic"));
            match.setText(title);
            match.setSubtext(details.isEmpty() ? i18n("Navidrome") : details.join(QStringLiteral(" • ")));
            match.setId(QStringLiteral("navidrome://song/%1").arg(id));
            match.setData(QVariantMap{
                {QStringLiteral("url"), streamUrl},
                {QStringLiteral("title"), title},
                {QStringLiteral("artist"), artist},
                {QStringLiteral("duration"), song.value(QStringLiteral("duration")).toInt()},
                {QStringLiteral("songId"), id},
                {QStringLiteral("albumId"), song.value(QStringLiteral("albumId")).toString()},
                {QStringLiteral("artistId"), song.value(QStringLiteral("artistId")).toString()},
                {QStringLiteral("radio"), radioMode},
            });
            match.setUrls({QUrl(streamUrl)});
            match.setActions({m_copyAction});
            matches.append(match);
            coverArtIds.append(song.value(QStringLiteral("coverArt")).toString());
        }

        const QJsonArray albums = resultObject.value(QStringLiteral("album")).toArray();
        relevance = 0.85;
        for (const QJsonValue &value : albums) {
            if (!showAlbums) {
                break;
            }
            const QJsonObject album = value.toObject();
            const QString name = album.value(QStringLiteral("name")).toString();
            const QString id = album.value(QStringLiteral("id")).toString();
            if (name.isEmpty() || id.isEmpty()) {
                continue;
            }

            QStringList details;
            const QString artist = album.value(QStringLiteral("artist")).toString();
            if (!artist.isEmpty()) {
                details << artist;
            }
            const int year = album.value(QStringLiteral("year")).toInt();
            if (year > 0) {
                details << QString::number(year);
            }
            const int songCount = album.value(QStringLiteral("songCount")).toInt();
            if (songCount > 0) {
                details << i18np("1 song", "%1 songs", songCount);
            }

            KRunner::QueryMatch match(this);
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::Moderate);
            match.setRelevance(relevance);
            relevance = qMax(0.5, relevance - 0.05);
            match.setIconName(QStringLiteral("folder-music"));
            match.setText(name);
            match.setSubtext(details.isEmpty() ? i18n("Album") : details.join(QStringLiteral(" • ")));
            match.setId(QStringLiteral("navidrome://album/%1").arg(id));
            // Prefix marks the data as an album id; run() fetches its tracks.
            // The "r" variant activates the album as radio.
            match.setData(QStringLiteral("%1:%2").arg(radioMode ? QStringLiteral("albumr") : QStringLiteral("album"), id));
            match.setActions({m_copyCollectionAction});
            matches.append(match);
            coverArtIds.append(album.value(QStringLiteral("coverArt")).toString());
        }

        const QJsonArray artists = resultObject.value(QStringLiteral("artist")).toArray();
        relevance = 0.82;
        for (const QJsonValue &value : artists) {
            if (!showArtists) {
                break;
            }
            const QJsonObject artist = value.toObject();
            const QString name = artist.value(QStringLiteral("name")).toString();
            const QString id = artist.value(QStringLiteral("id")).toString();
            if (name.isEmpty() || id.isEmpty()) {
                continue;
            }

            QStringList details;
            const int albumCount = artist.value(QStringLiteral("albumCount")).toInt();
            if (albumCount > 0) {
                details << i18np("1 album", "%1 albums", albumCount);
            }
            const int songCount = artist.value(QStringLiteral("songCount")).toInt();
            if (songCount > 0) {
                details << i18np("1 song", "%1 songs", songCount);
            }

            KRunner::QueryMatch match(this);
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::Moderate);
            match.setRelevance(relevance);
            relevance = qMax(0.5, relevance - 0.05);
            match.setIconName(QStringLiteral("view-media-artist"));
            match.setText(name);
            match.setSubtext(details.isEmpty() ? i18n("Artist") : details.join(QStringLiteral(" • ")));
            match.setId(QStringLiteral("navidrome://artist/%1").arg(id));
            // Prefix marks the data as an artist id; run() fetches its tracks.
            // The "r" variant activates the artist as radio.
            match.setData(QStringLiteral("%1:%2").arg(radioMode ? QStringLiteral("artistr") : QStringLiteral("artist"), id));
            match.setActions({m_copyCollectionAction});
            matches.append(match);
            coverArtIds.append(artist.value(QStringLiteral("coverArt")).toString());
        }

        const QJsonArray playlists = resultObject.value(QStringLiteral("playlist")).toArray();
        relevance = 0.8;
        for (const QJsonValue &value : playlists) {
            if (!showPlaylists) {
                break;
            }
            const QJsonObject playlist = value.toObject();
            const QString name = playlist.value(QStringLiteral("name")).toString();
            const QString id = playlist.value(QStringLiteral("id")).toString();
            if (name.isEmpty() || id.isEmpty()) {
                continue;
            }

            QStringList details;
            const QString owner = playlist.value(QStringLiteral("owner")).toString();
            if (!owner.isEmpty()) {
                details << owner;
            }
            const int songCount = playlist.value(QStringLiteral("songCount")).toInt();
            if (songCount > 0) {
                details << i18np("1 song", "%1 songs", songCount);
            }

            KRunner::QueryMatch match(this);
            match.setCategoryRelevance(KRunner::QueryMatch::CategoryRelevance::Moderate);
            match.setRelevance(relevance);
            relevance = qMax(0.5, relevance - 0.05);
            match.setIconName(QStringLiteral("view-media-playlist"));
            match.setText(name);
            match.setSubtext(details.isEmpty() ? i18n("Playlist") : details.join(QStringLiteral(" • ")));
            match.setId(QStringLiteral("navidrome://playlist/%1").arg(id));
            // Prefix marks the data as a playlist id; run() fetches its tracks.
            match.setData(QStringLiteral("%1:%2").arg(radioMode ? QStringLiteral("playlistr") : QStringLiteral("playlist"), id));
            match.setActions({m_copyCollectionAction});
            matches.append(match);
            coverArtIds.append(playlist.value(QStringLiteral("coverArt")).toString());
        }

        loop.quit();
    });

    loop.exec();
    if (reply->isRunning()) {
        reply->abort();
    }

    if (!matches.isEmpty() && context.isValid()) {
        if (m_config.coverArtEnabled) {
            applyCoverArt(matches, coverArtIds, context);
        }
        context.addMatches(matches);
    }
}

void NavidromeRunner::applyCoverArt(QList<KRunner::QueryMatch> &matches, const QList<QString> &coverArtIds, const KRunner::RunnerContext &context)
{
    // Unique cover ids that are not cached yet.
    QSet<QString> missing;
    for (const QString &coverId : coverArtIds) {
        if (coverId.isEmpty()) {
            continue;
        }
        QMutexLocker locker(&m_coverMutex);
        if (!m_coverCache.contains(coverId)) {
            missing.insert(coverId);
        }
    }
    // Covers already downloaded last time stay instant across keystrokes.

    if (!missing.isEmpty()) {
        QNetworkAccessManager networkManager;
        QEventLoop loop;
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        QTimer validityTimer;
        validityTimer.setInterval(100);
        connect(&validityTimer, &QTimer::timeout, &loop, [&context, &loop]() {
            if (!context.isValid()) {
                loop.quit();
            }
        });
        validityTimer.start();
        int pending = missing.size();
        for (const QString &coverId : missing) {
            const QUrl url = buildRestUrl(QStringLiteral("getCoverArt.view"),
                                          {{QStringLiteral("id"), coverId}, {QStringLiteral("size"), QStringLiteral("96")}},
                                          false);
            QNetworkRequest request(url);
            request.setTransferTimeout(2500);
            request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));
            QNetworkReply *coverReply = networkManager.get(request);
            connect(coverReply, &QNetworkReply::finished, coverReply, [this, coverReply, coverId, &loop, &pending]() {
                if (coverReply->error() == QNetworkReply::NoError) {
                    const QImage image = QImage::fromData(coverReply->readAll());
                    if (!image.isNull()) {
                        QMutexLocker locker(&m_coverMutex);
                        if (m_coverCache.size() >= 256) {
                            m_coverCache.clear();
                        }
                        m_coverCache.insert(coverId, image);
                    }
                }
                if (--pending <= 0) {
                    loop.quit();
                }
            });
        }
        loop.exec();
    }

    for (int i = 0; i < matches.size() && i < coverArtIds.size(); ++i) {
        const QString &coverId = coverArtIds.at(i);
        if (coverId.isEmpty()) {
            continue;
        }
        QImage image;
        {
            QMutexLocker locker(&m_coverMutex);
            image = m_coverCache.value(coverId);
        }
        if (!image.isNull()) {
            matches[i].setIcon(QIcon(QPixmap::fromImage(image)));
            // KRunner's results model prefers iconName over icon when both
            // are set, so clear the thematic fallback name for covers.
            matches[i].setIconName({});
        }
    }
}

MpvScrobbler::MpvScrobbler(QString baseUrl, QString username, QString token, QString salt, bool reportingEnabled, bool radioEnabled, int radioCount, int radioSeedType, int radioContextType, QString radioContextSeedId, int radioMinAlbumSongs, QObject *parent)
    : QObject(parent)
    , m_baseUrl(std::move(baseUrl))
    , m_username(std::move(username))
    , m_token(std::move(token))
    , m_salt(std::move(salt))
    , m_reportingEnabled(reportingEnabled)
    , m_radioEnabled(radioEnabled)
    , m_radioCount(radioCount)
    , m_radioSeedType(radioSeedType)
    , m_radioMinAlbumSongs(radioMinAlbumSongs)
    , m_radioContextType(radioContextType)
    , m_radioContextSeedId(std::move(radioContextSeedId))
{
    m_network = new QNetworkAccessManager(this);
}

void MpvScrobbler::registerTracks(const QList<NavidromeTrack> &tracks)
{
    for (const NavidromeTrack &track : tracks) {
        if (!track.songId.isEmpty()) {
            m_songIds.insert(track.songId, {track.albumId, track.artistId});
            m_queuedSongIds.insert(track.songId);
        }
    }
}

void MpvScrobbler::start(QProcess *process, const QString &socketPath)
{
    m_process = process;
    m_socketPath = socketPath;
    QFile::remove(m_socketPath); // stale socket from a previous run

    m_socket = new QLocalSocket(this);
    connect(m_socket, &QLocalSocket::readyRead, this, &MpvScrobbler::onSocketReadyRead);
    connect(m_socket, &QLocalSocket::connected, this, &MpvScrobbler::sendObserve);

    m_connectTimer = new QTimer(this);
    m_connectTimer->setInterval(200);
    connect(m_connectTimer, &QTimer::timeout, this, &MpvScrobbler::tryConnect);
    m_connectTimer->start();
    tryConnect();

    // Periodic position reports keep the Navidrome UI's Now Playing session fresh.
    m_reportTimer = new QTimer(this);
    m_reportTimer->setInterval(10000);
    connect(m_reportTimer, &QTimer::timeout, this, [this]() {
        if (!m_currentSongId.isEmpty() && !m_paused && !m_stoppedSent) {
            sendReport(QStringLiteral("playing"), qint64(m_position * 1000));
        }
    });
    m_reportTimer->start();

    connect(m_process, &QProcess::finished, this, &MpvScrobbler::onProcessFinished);
    connect(m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            onProcessFinished();
        }
    });
}

void MpvScrobbler::tryConnect()
{
    if (!m_process) {
        m_connectTimer->stop();
        return;
    }
    // Note: the process may not have been started yet when start() is called;
    // keep retrying and let the finished/error handlers clean up.
    if (m_socket->state() == QLocalSocket::ConnectedState || m_socket->state() == QLocalSocket::ConnectingState) {
        return;
    }
    m_socket->connectToServer(m_socketPath);
}

void MpvScrobbler::sendObserve()
{
    m_connectTimer->stop();
    m_socket->write("{\"command\": [\"observe_property\", 1, \"path\"]}\n"
                    "{\"command\": [\"observe_property\", 2, \"playback-time\"]}\n"
                    "{\"command\": [\"observe_property\", 3, \"duration\"]}\n"
                    "{\"command\": [\"observe_property\", 4, \"pause\"]}\n"
                    "{\"command\": [\"observe_property\", 5, \"playlist-pos\"]}\n"
                    "{\"command\": [\"observe_property\", 6, \"playlist-count\"]}\n");
    m_socket->flush();
}

void MpvScrobbler::onSocketReadyRead()
{
    m_buffer += m_socket->readAll();
    int newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
        const QByteArray line = m_buffer.left(newline);
        m_buffer.remove(0, newline + 1);
        if (line.isEmpty()) {
            continue;
        }
        const QJsonObject event = QJsonDocument::fromJson(line).object();
        const QString type = event.value(QStringLiteral("event")).toString();
        if (type == QLatin1String("end-file")) {
            if (event.value(QStringLiteral("reason")).toString() == QLatin1String("eof")) {
                m_position = m_duration;
                m_maxPosition = qMax(m_maxPosition, m_duration);
            }
            finishCurrentTrack();
        } else if (type == QLatin1String("property-change")) {
            const int id = event.value(QStringLiteral("id")).toInt();
            if (id == 1) {
                const QString songId = songIdFromPath(event.value(QStringLiteral("data")).toString());
                if (songId != m_currentSongId) {
                    finishCurrentTrack();
                    beginTrack(songId);
                }
            } else if (id == 2) {
                m_position = event.value(QStringLiteral("data")).toDouble();
                m_maxPosition = qMax(m_maxPosition, m_position);
                maybeRequestRadio();
            } else if (id == 3) {
                m_duration = event.value(QStringLiteral("data")).toDouble();
                maybeRequestRadio();
            } else if (id == 5) {
                m_playlistPos = event.value(QStringLiteral("data")).toInt();
                maybeRequestRadio();
            } else if (id == 6) {
                m_playlistCount = event.value(QStringLiteral("data")).toInt();
                maybeRequestRadio();
            } else if (id == 4) {
                const bool paused = event.value(QStringLiteral("data")).toBool();
                if (paused != m_paused) {
                    m_paused = paused;
                    if (!m_currentSongId.isEmpty() && !m_stoppedSent) {
                        sendReport(paused ? QStringLiteral("paused") : QStringLiteral("playing"), qint64(m_position * 1000));
                    }
                }
            }
        }
    }
}

void MpvScrobbler::onProcessFinished()
{
    finishCurrentTrack();
    m_connectTimer->stop();
    m_reportTimer->stop();
    if (m_socket) {
        m_socket->disconnect();
        m_socket->close();
    }
    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }
    deleteLater();
}

void MpvScrobbler::finishCurrentTrack()
{
    if (m_currentSongId.isEmpty() || m_stoppedSent) {
        return;
    }
    m_stoppedSent = true;
    // The server registers the play/scrobble if this position passes its
    // threshold (half the track, or 4 minutes), and removes the UI session.
    sendReport(QStringLiteral("stopped"), qint64(m_maxPosition * 1000));
}

void MpvScrobbler::beginTrack(const QString &songId)
{
    m_currentSongId = songId;
    m_position = 0;
    m_maxPosition = 0;
    m_duration = 0;
    m_paused = false;
    m_stoppedSent = false;
    m_radioRequested = false;
    if (!songId.isEmpty()) {
        sendReport(QStringLiteral("playing"), 0);
    }
}

QString MpvScrobbler::songIdFromPath(const QString &path) const
{
    return QUrlQuery(QUrl(path).query()).queryItemValue(QStringLiteral("id"));
}

QUrl MpvScrobbler::restUrl(const QString &endpoint, const QList<QPair<QString, QString>> &extraParams) const
{
    QUrl url(QStringLiteral("%1/rest/%2").arg(m_baseUrl, endpoint));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("u"), m_username);
    query.addQueryItem(QStringLiteral("t"), m_token);
    query.addQueryItem(QStringLiteral("s"), m_salt);
    query.addQueryItem(QStringLiteral("v"), QStringLiteral("1.16.1"));
    query.addQueryItem(QStringLiteral("c"), QStringLiteral("krunner-navidrome"));
    query.addQueryItem(QStringLiteral("f"), QStringLiteral("json"));
    for (const auto &[key, value] : extraParams) {
        query.addQueryItem(key, value);
    }
    url.setQuery(query);
    return url;
}

QString MpvScrobbler::streamUrlForId(const QString &songId) const
{
    QUrl url = restUrl(QStringLiteral("stream.view"), {{QStringLiteral("id"), songId}});
    // stream.view must not get f=json; restUrl adds it, so rebuild without.
    QUrlQuery query(url.query());
    query.removeQueryItem(QStringLiteral("f"));
    url.setQuery(query);
    return url.toString();
}

void MpvScrobbler::maybeRequestRadio()
{
    if (!m_radioEnabled || m_radioCount <= 0 || m_radioRequested || m_radioFetchInFlight || m_currentSongId.isEmpty()) {
        return;
    }
    if (m_playlistCount <= 0 || m_playlistPos != m_playlistCount - 1 || m_duration <= 0) {
        return;
    }
    // Fire as soon as the last song has loaded (its duration is known),
    // rather than waiting until shortly before it ends.
    m_radioRequested = true;
    fetchSimilarSongs(m_currentSongId);
}

void MpvScrobbler::fetchSimilarSongs(const QString &seedSongId)
{
    if (!m_radioContextSeedId.isEmpty()) {
        // First automatic radio batch: seed by the activated entity itself
        // (song/album/artist playback), regardless of the configured seed type.
        const QString seedId = m_radioContextSeedId;
        m_radioContextSeedId.clear();
        requestSimilarSongs(seedId);
        return;
    }
    // Later batches (and playlists) seed by entity type resolved from the
    // last track: the activated entity's type if set, else the configured type.
    const int effectiveType = m_radioContextType >= 0 ? m_radioContextType : m_radioSeedType;
    if (effectiveType == 0) {
        requestSimilarSongs(seedSongId);
        return;
    }
    const auto ids = m_songIds.value(seedSongId);
    QString seedId = effectiveType == 1 ? ids.first : ids.second;
    if (!seedId.isEmpty()) {
        requestSimilarSongs(seedId);
        return;
    }
    m_radioFetchInFlight = true;
    const QUrl url = restUrl(QStringLiteral("getSong.view"), {{QStringLiteral("id"), seedSongId}});
    QNetworkRequest request(url);
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seedSongId, effectiveType]() {
        QString resolved;
        if (reply->error() == QNetworkReply::NoError) {
            const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
            const QJsonObject song = document.object().value(QStringLiteral("subsonic-response")).toObject().value(QStringLiteral("song")).toObject();
            const QString albumId = song.value(QStringLiteral("albumId")).toString();
            const QString artistId = song.value(QStringLiteral("artistId")).toString();
            m_songIds.insert(seedSongId, {albumId, artistId});
            resolved = effectiveType == 1 ? albumId : artistId;
        } else {
            qWarning() << "Navidrome song lookup for radio seed failed:" << reply->errorString();
        }
        reply->deleteLater();
        m_radioFetchInFlight = false;
        if (resolved.isEmpty()) {
            qWarning() << "Navidrome song radio: could not resolve seed for song" << seedSongId;
            return;
        }
        requestSimilarSongs(resolved);
    });
}

void MpvScrobbler::requestSimilarSongs(const QString &seedId)
{
    if (seedId.isEmpty()) {
        return;
    }
    m_radioFetchInFlight = true;
    const QUrl url = restUrl(QStringLiteral("getSimilarSongs.view"),
                             {{QStringLiteral("id"), seedId}, {QStringLiteral("count"), QString::number(m_radioCount)}});
    QNetworkRequest request(url);
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, seedId]() {
        QList<NavidromeTrack> tracks;
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Navidrome song radio request failed:" << reply->errorString();
        } else {
            const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
            const QJsonObject root = document.object().value(QStringLiteral("subsonic-response")).toObject();
            const QJsonArray songs = root.value(QStringLiteral("similarSongs")).toObject().value(QStringLiteral("song")).toArray();
            for (const QJsonValue &value : songs) {
                const QJsonObject song = value.toObject();
                const QString id = song.value(QStringLiteral("id")).toString();
                // Never append the seed song itself, nor any song already in
                // the playlist (e.g. tracks of the album just played).
                if (!id.isEmpty() && id != seedId && !m_queuedSongIds.contains(id)) {
                    const QString albumId = song.value(QStringLiteral("albumId")).toString();
                    const QString artistId = song.value(QStringLiteral("artistId")).toString();
                    m_songIds.insert(id, {albumId, artistId});
                    tracks.append(NavidromeTrack{streamUrlForId(id),
                                                  song.value(QStringLiteral("title")).toString(),
                                                  song.value(QStringLiteral("artist")).toString(),
                                                  song.value(QStringLiteral("duration")).toInt(),
                                                  id,
                                                  albumId,
                                                  artistId});
                }
            }
        }
        reply->deleteLater();
        for (const NavidromeTrack &track : tracks) {
            m_queuedSongIds.insert(track.songId);
        }
        filterShortAlbumTracks(tracks, m_network, [this](const QString &albumId) {
                                  return restUrl(QStringLiteral("getAlbum.view"), {{QStringLiteral("id"), albumId}});
                              },
                              m_radioMinAlbumSongs);
        m_radioFetchInFlight = false;

        if (tracks.isEmpty() || !m_socket || m_socket->state() != QLocalSocket::ConnectedState) {
            return;
        }
        // Append a titled .m3u playlist. loadlist (unlike loadfile) expands
        // it into entries immediately, so the playlist view shows the
        // "Artist - Title" entries instead of a single .m3u placeholder.
        const QString m3u = writeM3u(tracks, QDir::temp().filePath(QStringLiteral("krunner-navidrome-radio.m3u")));
        if (!m3u.isEmpty()) {
            const QJsonObject command{{QStringLiteral("command"), QJsonArray{QStringLiteral("loadlist"), m3u, QStringLiteral("append")}}};
            m_socket->write(QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n');
        } else {
            for (const NavidromeTrack &track : tracks) {
                const QJsonObject command{{QStringLiteral("command"), QJsonArray{QStringLiteral("loadfile"), track.url, QStringLiteral("append")}}};
                m_socket->write(QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n');
            }
        }
        m_socket->flush();
    });
}

void MpvScrobbler::sendReport(const QString &state, qint64 positionMs)
{
    if (!m_reportingEnabled || m_currentSongId.isEmpty() || m_baseUrl.isEmpty()) {
        return;
    }
    QUrl url(QStringLiteral("%1/rest/reportPlayback.view").arg(m_baseUrl));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("u"), m_username);
    query.addQueryItem(QStringLiteral("t"), m_token);
    query.addQueryItem(QStringLiteral("s"), m_salt);
    query.addQueryItem(QStringLiteral("v"), QStringLiteral("1.16.1"));
    query.addQueryItem(QStringLiteral("c"), QStringLiteral("krunner-navidrome"));
    query.addQueryItem(QStringLiteral("f"), QStringLiteral("json"));
    query.addQueryItem(QStringLiteral("mediaId"), m_currentSongId);
    query.addQueryItem(QStringLiteral("mediaType"), QStringLiteral("song"));
    query.addQueryItem(QStringLiteral("positionMs"), QString::number(positionMs));
    query.addQueryItem(QStringLiteral("state"), state);
    query.addQueryItem(QStringLiteral("playbackRate"), QStringLiteral("1.0"));
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));
    QNetworkReply *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply]() {
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Navidrome playback report failed:" << reply->errorString();
        }
        reply->deleteLater();
    });
}

void NavidromeRunner::launchUrls(const QList<NavidromeTrack> &tracks)
{
    if (tracks.isEmpty()) {
        return;
    }
    QStringList urls;
    urls.reserve(tracks.size());
    for (const NavidromeTrack &track : tracks) {
        urls << track.url;
    }

    if (!m_config.playerCommand.isEmpty()) {
        // The player command may include arguments (e.g. "mpv --replaygain=album");
        // stream URLs are appended last. Multiple URLs play back to back as a playlist.
        QStringList args = QProcess::splitCommand(m_config.playerCommand);
        if (!args.isEmpty()) {
            const QString program = args.takeFirst();
            const bool isMpv = QFileInfo(program).fileName().compare(QStringLiteral("mpv"), Qt::CaseInsensitive) == 0;
            const bool trackRadio = !tracks.isEmpty() && tracks.constFirst().radio;
            if (isMpv && m_config.isConfigured() && (m_config.scrobble || m_config.radioEnabled || trackRadio)) {
                // Hand mpv an .m3u with titles so its playlist shows
                // "Artist - Title" instead of raw stream URLs.
                const QString m3u = writeM3u(tracks, QDir::temp().filePath(QStringLiteral("krunner-navidrome-playlist.m3u")));
                args += m3u.isEmpty() ? urls : QStringList{m3u};
                launchMpv(program, args, tracks);
                return;
            }
            args += urls;
            QProcess::startDetached(program, args);
        }
        return;
    }

    if (tracks.size() == 1) {
        QDesktopServices::openUrl(QUrl(urls.constFirst()));
        return;
    }

    // No explicit player: hand the default audio player an .m3u playlist.
    const QString path = writeM3u(tracks, QDir::temp().filePath(QStringLiteral("krunner-navidrome-playlist.m3u")));
    if (!path.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(path));
    }
}

void NavidromeRunner::launchMpv(const QString &program, QStringList args, const QList<NavidromeTrack> &tracks)
{
    QString ipcPath;
    for (int i = 0; i < args.size(); ++i) {
        if (args.at(i) == QLatin1String("--input-ipc-server") && i + 1 < args.size()) {
            ipcPath = args.at(i + 1);
        } else if (args.at(i).startsWith(QLatin1String("--input-ipc-server="))) {
            ipcPath = args.at(i).mid(qstrlen("--input-ipc-server="));
        }
    }
    if (ipcPath.isEmpty()) {
        ipcPath = QDir::temp().filePath(QStringLiteral("krunner-navidrome-%1.sock").arg(QUuid::createUuid().toString(QUuid::WithoutBraces).left(8)));
        args.prepend(QStringLiteral("--input-ipc-server=%1").arg(ipcPath));
    }

    const NavidromeTrack firstTrack = tracks.isEmpty() ? NavidromeTrack{} : tracks.constFirst();
    const bool radioEff = m_config.radioEnabled || firstTrack.radio;
    const int radioCountEff = radioEff ? (m_config.radioCount > 0 ? m_config.radioCount : 10) : 0;

    auto *process = new QProcess();
    auto *scrobbler = new MpvScrobbler(m_config.baseUrl, m_config.username, m_config.token, m_config.salt, m_config.scrobble, radioEff, radioCountEff, m_config.radioSeedType, firstTrack.radioContextType, firstTrack.radioSeedId, m_config.radioMinAlbumSongs);
    scrobbler->registerTracks(tracks);
    scrobbler->start(process, ipcPath);
    process->start(program, args);
}

void NavidromeRunner::fetchAndPlayCollection(const QString &endpoint, const QString &collectionKey, const QString &entryKey, const QString &collectionId, bool copyOnly, bool radio, const QString &radioSeedId, int radioContextType)
{
    auto *networkManager = new QNetworkAccessManager(this);
    QNetworkRequest request(buildRestUrl(endpoint, {{QStringLiteral("id"), collectionId}}, true));
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));

    QNetworkReply *reply = networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, networkManager, collectionKey, entryKey, copyOnly, radio, radioSeedId, radioContextType]() {
        QList<NavidromeTrack> tracks;
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Navidrome collection request failed:" << reply->errorString();
        } else {
            const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
            const QJsonObject root = document.object().value(QStringLiteral("subsonic-response")).toObject();
            if (root.value(QStringLiteral("status")).toString() != QStringLiteral("ok")) {
                const QJsonObject error = root.value(QStringLiteral("error")).toObject();
                qWarning() << "Navidrome error" << error.value(QStringLiteral("code")).toInt() << ":"
                           << error.value(QStringLiteral("message")).toString();
            } else {
                const QJsonArray entries = root.value(collectionKey).toObject().value(entryKey).toArray();
                tracks.reserve(entries.size());
                for (const QJsonValue &value : entries) {
                    const QJsonObject entry = value.toObject();
                    const QString id = entry.value(QStringLiteral("id")).toString();
                    if (!id.isEmpty()) {
                        tracks.append(NavidromeTrack{streamUrlForId(id),
                                                      entry.value(QStringLiteral("title")).toString(),
                                                      entry.value(QStringLiteral("artist")).toString(),
                                                      entry.value(QStringLiteral("duration")).toInt(),
                                                      id,
                                                      entry.value(QStringLiteral("albumId")).toString(),
                                                      entry.value(QStringLiteral("artistId")).toString()});
                    }
                }
            }
        }
        reply->deleteLater();
        networkManager->deleteLater();

        if (tracks.isEmpty()) {
            return;
        }
        if (copyOnly) {
            QStringList urls;
            urls.reserve(tracks.size());
            for (const NavidromeTrack &track : tracks) {
                urls << track.url;
            }
            QGuiApplication::clipboard()->setText(urls.join(QLatin1Char('\n')));
            return;
        }
        for (NavidromeTrack &track : tracks) {
            track.radio = radio;
            track.radioSeedId = radioSeedId;
            track.radioContextType = radioContextType;
        }
        launchUrls(tracks);
    });
}

void NavidromeRunner::fetchAndPlayArtist(const QString &artistId, bool copyOnly, bool radio, const QString &radioSeedId, int radioContextType)
{
    auto *networkManager = new QNetworkAccessManager(this);
    QNetworkRequest request(buildRestUrl(QStringLiteral("getArtist.view"), {{QStringLiteral("id"), artistId}}, true));
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));

    QNetworkReply *reply = networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, networkManager, copyOnly, radio, radioSeedId, radioContextType]() {
        QStringList albumIds;
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Navidrome artist request failed:" << reply->errorString();
        } else {
            const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
            const QJsonObject root = document.object().value(QStringLiteral("subsonic-response")).toObject();
            const QJsonArray albums = root.value(QStringLiteral("artist")).toObject().value(QStringLiteral("album")).toArray();
            for (const QJsonValue &value : albums) {
                const QString id = value.toObject().value(QStringLiteral("id")).toString();
                if (!id.isEmpty() && albumIds.size() < 50) {
                    albumIds << id;
                }
            }
        }
        reply->deleteLater();
        if (albumIds.isEmpty()) {
            networkManager->deleteLater();
            return;
        }

        // Fetch every album's tracks in parallel, then play in album order.
        struct State {
            QVector<QList<NavidromeTrack>> byAlbum;
            int remaining = 0;
        };
        auto state = std::make_shared<State>();
        state->byAlbum = QVector<QList<NavidromeTrack>>(albumIds.size());
        state->remaining = albumIds.size();
        for (int i = 0; i < albumIds.size(); ++i) {
            QNetworkRequest albumRequest(buildRestUrl(QStringLiteral("getAlbum.view"), {{QStringLiteral("id"), albumIds.at(i)}}, true));
            albumRequest.setTransferTimeout(5000);
            albumRequest.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));
            QNetworkReply *albumReply = networkManager->get(albumRequest);
            connect(albumReply, &QNetworkReply::finished, this, [this, albumReply, networkManager, state, i, copyOnly, radio, radioSeedId, radioContextType]() {
                if (albumReply->error() == QNetworkReply::NoError) {
                    const QJsonDocument document = QJsonDocument::fromJson(albumReply->readAll());
                    const QJsonObject root = document.object().value(QStringLiteral("subsonic-response")).toObject();
                    const QJsonArray songs = root.value(QStringLiteral("album")).toObject().value(QStringLiteral("song")).toArray();
                    for (const QJsonValue &value : songs) {
                        const QJsonObject song = value.toObject();
                        const QString id = song.value(QStringLiteral("id")).toString();
                        if (!id.isEmpty()) {
                            state->byAlbum[i].append(NavidromeTrack{streamUrlForId(id),
                                                                     song.value(QStringLiteral("title")).toString(),
                                                                     song.value(QStringLiteral("artist")).toString(),
                                                                     song.value(QStringLiteral("duration")).toInt(),
                                                                     id,
                                                                     song.value(QStringLiteral("albumId")).toString(),
                                                                     song.value(QStringLiteral("artistId")).toString()});
                        }
                    }
                }
                albumReply->deleteLater();
                if (--state->remaining > 0) {
                    return;
                }
                networkManager->deleteLater();
                QList<NavidromeTrack> tracks;
                for (const QList<NavidromeTrack> &albumTracks : state->byAlbum) {
                    tracks += albumTracks;
                }
                if (tracks.isEmpty()) {
                    return;
                }
                if (copyOnly) {
                    QStringList urls;
                    urls.reserve(tracks.size());
                    for (const NavidromeTrack &track : tracks) {
                        urls << track.url;
                    }
                    QGuiApplication::clipboard()->setText(urls.join(QLatin1Char('\n')));
                    return;
                }
                for (NavidromeTrack &track : tracks) {
                    track.radio = radio;
                    track.radioSeedId = radioSeedId;
                    track.radioContextType = radioContextType;
                }
                launchUrls(tracks);
            });
        }
    });
}

void NavidromeRunner::fetchSimilarAndPlay(const QString &seedId, bool copyOnly, int radioContextType)
{
    const int count = m_config.radioCount > 0 ? m_config.radioCount : 10;
    auto *networkManager = new QNetworkAccessManager(this);
    QNetworkRequest request(buildRestUrl(QStringLiteral("getSimilarSongs.view"),
                                         {{QStringLiteral("id"), seedId}, {QStringLiteral("count"), QString::number(count)}},
                                         true));
    request.setTransferTimeout(5000);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("krunner-navidrome/0.1"));

    QNetworkReply *reply = networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, networkManager, copyOnly, radioContextType, seedId]() {
        QList<NavidromeTrack> tracks;
        if (reply->error() != QNetworkReply::NoError) {
            qWarning() << "Navidrome similar songs request failed:" << reply->errorString();
        } else {
            const QJsonDocument document = QJsonDocument::fromJson(reply->readAll());
            const QJsonObject root = document.object().value(QStringLiteral("subsonic-response")).toObject();
            const QJsonArray songs = root.value(QStringLiteral("similarSongs")).toObject().value(QStringLiteral("song")).toArray();
            for (const QJsonValue &value : songs) {
                const QJsonObject song = value.toObject();
                const QString id = song.value(QStringLiteral("id")).toString();
                // Song radio: Navidrome includes the seed song itself; don't play it again.
                if (!id.isEmpty() && !(radioContextType == 0 && id == seedId)) {
                    NavidromeTrack track{streamUrlForId(id),
                                         song.value(QStringLiteral("title")).toString(),
                                         song.value(QStringLiteral("artist")).toString(),
                                         song.value(QStringLiteral("duration")).toInt(),
                                         id,
                                         song.value(QStringLiteral("albumId")).toString(),
                                         song.value(QStringLiteral("artistId")).toString()};
                    // Keep radio going: appended batches seed by activated entity type.
                    track.radio = true;
                    track.radioContextType = radioContextType;
                    tracks.append(track);
                }
            }
        }
        filterShortAlbumTracks(tracks, networkManager, [this](const QString &albumId) {
                                 return buildRestUrl(QStringLiteral("getAlbum.view"), {{QStringLiteral("id"), albumId}}, true);
                             },
                             m_config.radioMinAlbumSongs);
        reply->deleteLater();
        networkManager->deleteLater();

        if (tracks.isEmpty()) {
            qWarning() << "Navidrome song radio: no similar songs found";
            return;
        }
        if (copyOnly) {
            QStringList urls;
            urls.reserve(tracks.size());
            for (const NavidromeTrack &track : tracks) {
                urls << track.url;
            }
            QGuiApplication::clipboard()->setText(urls.join(QLatin1Char('\n')));
            return;
        }
        launchUrls(tracks);
    });
}

void NavidromeRunner::run(const KRunner::RunnerContext &context, const KRunner::QueryMatch &match)
{
    Q_UNUSED(context)
    const QVariant dataValue = match.data();
    if (dataValue.isNull()) {
        return;
    }

    const bool copyOnly = match.selectedAction() && match.selectedAction().id() == QLatin1String("copy-stream-url");

    if (dataValue.canConvert<QVariantMap>()) {
        // Plain song match: data carries the stream URL plus display metadata.
        const QVariantMap data = dataValue.toMap();
        const QString streamUrl = data.value(QStringLiteral("url")).toString();
        if (streamUrl.isEmpty()) {
            return;
        }
        NavidromeTrack track{streamUrl,
                             data.value(QStringLiteral("title")).toString(),
                             data.value(QStringLiteral("artist")).toString(),
                             data.value(QStringLiteral("duration")).toInt(),
                             data.value(QStringLiteral("songId")).toString(),
                             data.value(QStringLiteral("albumId")).toString(),
                             data.value(QStringLiteral("artistId")).toString()};
        track.radio = data.value(QStringLiteral("radio")).toBool();
        // Automatic radio context: standard song playback seeds by this song.
        track.radioContextType = 0;
        track.radioSeedId = track.songId;
        if (track.radio) {
            // Radio activation plays similar songs directly, not the song itself.
            const QString seedId = !track.songId.isEmpty() ? track.songId
                                                           : QUrlQuery(QUrl(track.url).query()).queryItemValue(QStringLiteral("id"));
            fetchSimilarAndPlay(seedId, copyOnly, 0);
            return;
        }
        if (copyOnly) {
            QGuiApplication::clipboard()->setText(streamUrl);
            return;
        }
        launchUrls({track});
        return;
    }

    const QString data = dataValue.toString();
    if (data.isEmpty()) {
        return;
    }
    if (data.startsWith(QStringLiteral("artistr:"))) {
        fetchSimilarAndPlay(data.mid(8), copyOnly, 2);
        return;
    }
    if (data.startsWith(QStringLiteral("artist:"))) {
        const QString id = data.mid(7);
        fetchAndPlayArtist(id, copyOnly, false, id, 2);
        return;
    }
    if (data.startsWith(QStringLiteral("albumr:"))) {
        // Album radio: play the album first (even when short), then let the
        // watcher append similars seeded by this album, excluding songs
        // from short albums and tracks already played.
        const QString id = data.mid(7);
        fetchAndPlayCollection(QStringLiteral("getAlbum.view"), QStringLiteral("album"), QStringLiteral("song"), id, copyOnly, true, id, 1);
        return;
    }
    if (data.startsWith(QStringLiteral("album:"))) {
        const QString id = data.mid(6);
        fetchAndPlayCollection(QStringLiteral("getAlbum.view"), QStringLiteral("album"), QStringLiteral("song"), id, copyOnly, false, id, 1);
        return;
    }
    if (data.startsWith(QStringLiteral("playlistr:"))) {
        fetchAndPlayCollection(QStringLiteral("getPlaylist.view"), QStringLiteral("playlist"), QStringLiteral("entry"), data.mid(10), copyOnly, true);
        return;
    }
    if (data.startsWith(QStringLiteral("playlist:"))) {
        fetchAndPlayCollection(QStringLiteral("getPlaylist.view"), QStringLiteral("playlist"), QStringLiteral("entry"), data.mid(9), copyOnly);
        return;
    }

    // Legacy song match: data is the stream URL.
    if (copyOnly) {
        QGuiApplication::clipboard()->setText(data);
        return;
    }
    launchUrls({NavidromeTrack{data, {}, {}, -1}});
}

K_PLUGIN_CLASS_WITH_JSON(NavidromeRunner, "navidrome.json")

#include "navidromerunner.moc"
