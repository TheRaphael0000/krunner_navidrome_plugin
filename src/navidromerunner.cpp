#include "navidromerunner.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QEventLoop>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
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
    m_config.maxResults = qBound(1, group.readEntry("MaxResults", 10), 50);

    // Subsonic token auth: token = md5(password + salt). A fresh salt per
    // reload keeps passwords out of request URLs.
    m_config.salt = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_config.token = QString::fromLatin1(QCryptographicHash::hash((m_config.password + m_config.salt).toUtf8(), QCryptographicHash::Md5).toHex());

    setSyntaxes({
        KRunner::RunnerSyntax(QStringLiteral("%1 :q:").arg(m_config.triggerWord),
                              i18n("Search for songs on your Navidrome server")),
        KRunner::RunnerSyntax(QStringLiteral("navidrome :q:"),
                              i18n("Search for songs on your Navidrome server")),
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

    QString term;
    if (context.singleRunnerQueryMode()) {
        term = query;
    } else {
        const QStringList triggers = {m_config.triggerWord, QStringLiteral("navidrome")};
        bool matched = false;
        for (const QString &trigger : triggers) {
            if (query.compare(trigger, Qt::CaseInsensitive) == 0) {
                matched = true;
                term.clear();
                break;
            }
            if (query.startsWith(trigger + QLatin1Char(' '), Qt::CaseInsensitive)) {
                matched = true;
                term = query.mid(trigger.size() + 1).trimmed();
                break;
            }
        }
        if (!matched) {
            return;
        }
    }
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

    const QUrl url = buildRestUrl(QStringLiteral("search2.view"),
                                  {
                                      {QStringLiteral("query"), term},
                                      {QStringLiteral("songCount"), QString::number(m_config.maxResults)},
                                      {QStringLiteral("albumCount"), QStringLiteral("0")},
                                      {QStringLiteral("artistCount"), QStringLiteral("0")},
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

    QNetworkReply *reply = networkManager.get(request);
    connect(reply, &QNetworkReply::finished, reply, [this, reply, &context, &loop]() {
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

        const QJsonArray songs = root.value(QStringLiteral("searchResult2")).toObject().value(QStringLiteral("song")).toArray();
        QList<KRunner::QueryMatch> matches;
        matches.reserve(songs.size());
        qreal relevance = 0.9;
        for (const QJsonValue &value : songs) {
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
            match.setData(streamUrl);
            match.setUrls({QUrl(streamUrl)});
            match.setActions({m_copyAction});
            matches.append(match);
        }

        if (context.isValid()) {
            context.addMatches(matches);
        }
        loop.quit();
    });

    loop.exec();
    if (reply->isRunning()) {
        reply->abort();
    }
}

void NavidromeRunner::run(const KRunner::RunnerContext &context, const KRunner::QueryMatch &match)
{
    Q_UNUSED(context)
    const QString streamUrl = match.data().toString();
    if (streamUrl.isEmpty()) {
        return;
    }

    if (match.selectedAction() && match.selectedAction().id() == QLatin1String("copy-stream-url")) {
        QGuiApplication::clipboard()->setText(streamUrl);
        return;
    }

    if (!m_config.playerCommand.isEmpty()) {
        QProcess::startDetached(m_config.playerCommand, {streamUrl});
        return;
    }

    QDesktopServices::openUrl(QUrl(streamUrl));
}

K_PLUGIN_CLASS_WITH_JSON(NavidromeRunner, "navidrome.json")

#include "navidromerunner.moc"
