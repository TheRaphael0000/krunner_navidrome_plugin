#pragma once

#include <KRunner/AbstractRunner>
#include <KRunner/Action>

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QSet>
#include <QUrl>

class QLocalSocket;
class QNetworkAccessManager;
class QProcess;
class QTimer;

// One playable track (song match, or an album/playlist/radio entry).
struct NavidromeTrack {
    QString url;
    QString title;
    QString artist;
    int duration = -1; // seconds, -1 = unknown
    QString songId{};
    QString albumId{};
    QString artistId{};
    bool radio = false; // launch as radio: append similar songs (see radioSeedId)
    QString radioSeedId{}; // entity id seeding the first radio batch (empty = use current track)
    int radioContextType = -1; // activated entity type for automatic radio: 0 song, 1 album, 2 artist, -1 = none (use seed setting)
};

/**
 * Watches one mpv process over its IPC socket and reports playback to
 * Navidrome via reportPlayback.view: "playing" when a track starts, with
 * periodic position updates (this is what shows up in the Navidrome UI's
 * Now Playing), "paused" on pause, and "stopped" with the final position
 * at track end (the server then registers the play/scrobbles if the
 * track was listened to enough).
 * Deletes itself (and its QProcess) when mpv exits.
 */
class MpvScrobbler : public QObject
{
    Q_OBJECT

public:
    MpvScrobbler(QString baseUrl, QString username, QString token, QString salt, bool reportingEnabled, bool radioEnabled, int radioCount, int radioSeedType, int radioContextType, QString radioContextSeedId, int radioMinAlbumSongs, QObject *parent = nullptr);

    void start(QProcess *process, const QString &socketPath);
    void registerTracks(const QList<NavidromeTrack> &tracks);

private Q_SLOTS:
    void tryConnect();
    void onSocketReadyRead();
    void onProcessFinished();

private:
    void sendObserve();
    void sendReport(const QString &state, qint64 positionMs);
    void maybeRequestRadio();
    void fetchSimilarSongs(const QString &seedSongId);
    void requestSimilarSongs(const QString &seedId);
    QUrl restUrl(const QString &endpoint, const QList<QPair<QString, QString>> &extraParams) const;
    QString streamUrlForId(const QString &songId) const;
    void finishCurrentTrack();
    void beginTrack(const QString &songId);
    QString songIdFromPath(const QString &path) const;

    QProcess *m_process = nullptr;
    QLocalSocket *m_socket = nullptr;
    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_connectTimer = nullptr;
    QTimer *m_reportTimer = nullptr;
    QString m_baseUrl;
    QString m_username;
    QString m_token;
    QString m_salt;
    QString m_socketPath;
    QByteArray m_buffer;
    QString m_currentSongId;
    double m_position = 0; // latest playback position, seconds
    double m_maxPosition = 0; // furthest playback position reached, seconds
    double m_duration = 0;
    bool m_paused = false;
    bool m_stoppedSent = false;
    bool m_reportingEnabled = true;
    bool m_radioEnabled = false;
    int m_radioCount = 0;
    int m_radioSeedType = 0; // configured seed type: 0 = song, 1 = album, 2 = artist
    int m_radioMinAlbumSongs = 5; // skip radio songs from albums with fewer songs (0 = off)
    int m_radioContextType = -1; // activated entity type for automatic radio (-1 = use m_radioSeedType)
    QString m_radioContextSeedId; // first automatic radio batch seed (activated entity id)
    QHash<QString, QPair<QString, QString>> m_songIds; // songId -> {albumId, artistId}
    QSet<QString> m_queuedSongIds; // every song queued in this mpv session (radio excludes repeats)
    int m_playlistPos = -1;
    int m_playlistCount = 0;
    bool m_radioRequested = false;
    bool m_radioFetchInFlight = false;
};

/**
 * KRunner plugin that searches songs on a Navidrome server (via its
 * Subsonic-compatible API) and plays the selected song.
 *
 * Queries must start with the configured trigger word (default "music",
 * "navidrome" is always accepted as an alias), e.g. "music daft punk".
 * In single-runner mode the whole query is used as the search term.
 */
class NavidromeRunner : public KRunner::AbstractRunner
{
    Q_OBJECT

public:
    explicit NavidromeRunner(QObject *parent, const KPluginMetaData &metaData);

    void match(KRunner::RunnerContext &context) override;
    void run(const KRunner::RunnerContext &context, const KRunner::QueryMatch &match) override;
    void reloadConfiguration() override;

private:
    struct Config {
        QString baseUrl; // e.g. https://music.example.com (no trailing "/rest")
        QString username;
        QString password;
        QString triggerWord = QStringLiteral("music");
        QString playerCommand; // empty = system default player; may include args, e.g. "mpv --replaygain=album"
        bool scrobble = true; // mpv only: report playback (now playing + scrobble) via reportPlayback.view
        bool radioEnabled = true; // mpv only: append similar songs as soon as the last song starts
        bool coverArtEnabled = true; // download cover art for match icons
        int radioMinAlbumSongs = 5; // radio batches skip songs from albums with fewer songs than this (0 = off)
        int radioCount = 10; // songs appended per radio batch (0 disables)
        int radioSeedType = 0; // 0 = song, 1 = album, 2 = artist
        int maxResults = 10;
        QString salt; // per-reload salt for Subsonic token auth
        QString token; // md5(password + salt)

        bool isConfigured() const
        {
            return !baseUrl.isEmpty() && !username.isEmpty() && !password.isEmpty();
        }
    };

    // Builds "<baseUrl>/rest/<endpoint>" with Subsonic auth parameters.
    QUrl buildRestUrl(const QString &endpoint, const QList<QPair<QString, QString>> &extraParams, bool json) const;
    QString streamUrlForId(const QString &songId) const;
    // Plays tracks (single song or a whole album/playlist).
    void launchUrls(const QList<NavidromeTrack> &tracks);
    // Launches mpv (args already include the URLs) and scrobbles via IPC.
    void launchMpv(const QString &program, QStringList args, const QList<NavidromeTrack> &tracks);
    // Fetches an album (getAlbum.view / "album" / "song") or a playlist
    // (getPlaylist.view / "playlist" / "entry") and plays/copies its tracks.
    void fetchAndPlayCollection(const QString &endpoint, const QString &collectionKey, const QString &entryKey, const QString &collectionId, bool copyOnly, bool radio = false, const QString &radioSeedId = {}, int radioContextType = -1);
    // Fetches all songs of an artist (getArtist.view albums, then each
    // album's tracks) and plays/copies them.
    void fetchAndPlayArtist(const QString &artistId, bool copyOnly, bool radio = false, const QString &radioSeedId = {}, int radioContextType = -1);
    // Radio activation: plays songs similar to the seed entity directly
    // (getSimilarSongs.view), instead of the entity's own tracks.
    void fetchSimilarAndPlay(const QString &seedId, bool copyOnly, int radioContextType = -1);

    // Downloads missing cover images for matches (parallel, cache-aware)
    // and applies them as match icons where available.
    void applyCoverArt(QList<KRunner::QueryMatch> &matches, const QList<QString> &coverArtIds, const KRunner::RunnerContext &context);

    KRunner::Action m_copyAction;
    KRunner::Action m_copyCollectionAction;
    Config m_config;
    QHash<QString, QImage> m_coverCache; // coverArt id -> image, guarded by m_coverMutex
    QMutex m_coverMutex;
};
