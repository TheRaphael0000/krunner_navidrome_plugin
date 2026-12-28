#pragma once

#include <KRunner/AbstractRunner>
#include <KRunner/Action>

#include <QUrl>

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
    // Plays a list of stream URLs (single song or a whole album/playlist).
    void launchUrls(const QStringList &urls);
    // Fetches an album (getAlbum.view / "album" / "song") or a playlist
    // (getPlaylist.view / "playlist" / "entry") and plays/copies its tracks.
    void fetchAndPlayCollection(const QString &endpoint, const QString &collectionKey, const QString &entryKey, const QString &collectionId, bool copyOnly);

    KRunner::Action m_copyAction;
    KRunner::Action m_copyCollectionAction;
    Config m_config;
};
