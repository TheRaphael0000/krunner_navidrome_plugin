#include "navidromeconfig.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QLineEdit>
#include <QSignalBlocker>
#include <QSpinBox>

#include <KConfigGroup>
#include <KLocalizedString>
#include <KPluginFactory>
#include <KSharedConfig>

namespace
{
constexpr auto ConfigFile = "krunnerrc";
// Must match the runner plugin's target/file name: AbstractRunner::config()
// uses the plugin id (derived from the plugin file name) as the group name.
constexpr auto PluginId = "krunner_navidrome";
constexpr auto DefaultTriggerWord = "music";
constexpr int DefaultMaxResults = 10;
}

NavidromeConfig::NavidromeConfig(QObject *parent, const KPluginMetaData &data)
    : KCModule(parent, data)
{
    auto *layout = new QFormLayout(widget());
    layout->setContentsMargins({});

    m_serverUrl = new QLineEdit(widget());
    m_serverUrl->setPlaceholderText(QStringLiteral("https://music.example.com"));
    layout->addRow(i18n("Server URL:"), m_serverUrl);

    m_username = new QLineEdit(widget());
    layout->addRow(i18n("Username:"), m_username);

    m_password = new QLineEdit(widget());
    m_password->setEchoMode(QLineEdit::Password);
    layout->addRow(i18n("Password:"), m_password);

    m_triggerWord = new QLineEdit(widget());
    m_triggerWord->setPlaceholderText(QString::fromLatin1(DefaultTriggerWord));
    layout->addRow(i18n("Trigger word:"), m_triggerWord);

    m_playerCommand = new QLineEdit(widget());
    m_playerCommand->setPlaceholderText(i18n("System default (e.g. mpv --replaygain=album)"));
    layout->addRow(i18n("Player command:"), m_playerCommand);

    m_maxResults = new QSpinBox(widget());
    m_maxResults->setRange(1, 50);
    m_maxResults->setValue(DefaultMaxResults);
    layout->addRow(i18n("Max results:"), m_maxResults);

    m_scrobble = new QCheckBox(i18n("Report playback & scrobble (mpv only)"), widget());
    m_scrobble->setChecked(true);
    layout->addRow(QString(), m_scrobble);

    const auto markChanged = [this]() {
        markAsChanged();
    };
    connect(m_serverUrl, &QLineEdit::textChanged, this, markChanged);
    connect(m_username, &QLineEdit::textChanged, this, markChanged);
    connect(m_password, &QLineEdit::textChanged, this, markChanged);
    connect(m_triggerWord, &QLineEdit::textChanged, this, markChanged);
    connect(m_playerCommand, &QLineEdit::textChanged, this, markChanged);
    connect(m_scrobble, &QCheckBox::toggled, this, markChanged);
    connect(m_maxResults, &QSpinBox::valueChanged, this, markChanged);
}

KConfigGroup NavidromeConfig::configGroup() const
{
    return KSharedConfig::openConfig(QString::fromLatin1(ConfigFile))
        ->group(QStringLiteral("Runners"))
        .group(QString::fromLatin1(PluginId));
}

void NavidromeConfig::load()
{
    const KConfigGroup group = configGroup();

    const QSignalBlocker blockServerUrl(m_serverUrl);
    const QSignalBlocker blockUsername(m_username);
    const QSignalBlocker blockPassword(m_password);
    const QSignalBlocker blockTriggerWord(m_triggerWord);
    const QSignalBlocker blockPlayerCommand(m_playerCommand);
    const QSignalBlocker blockScrobble(m_scrobble);
    const QSignalBlocker blockMaxResults(m_maxResults);

    m_serverUrl->setText(group.readEntry("ServerUrl", QString()));
    m_username->setText(group.readEntry("Username", QString()));
    m_password->setText(group.readEntry("Password", QString()));
    m_triggerWord->setText(group.readEntry("TriggerWord", QString::fromLatin1(DefaultTriggerWord)));
    m_playerCommand->setText(group.readEntry("PlayerCommand", QString()));
    m_scrobble->setChecked(group.readEntry("Scrobble", true));
    m_maxResults->setValue(group.readEntry("MaxResults", DefaultMaxResults));
}

void NavidromeConfig::save()
{
    KConfigGroup group = configGroup();
    group.writeEntry("ServerUrl", m_serverUrl->text().trimmed());
    group.writeEntry("Username", m_username->text().trimmed());
    group.writeEntry("Password", m_password->text());
    group.writeEntry("TriggerWord", m_triggerWord->text().trimmed().toLower());
    group.writeEntry("PlayerCommand", m_playerCommand->text().trimmed());
    group.writeEntry("Scrobble", m_scrobble->isChecked());
    group.writeEntry("MaxResults", m_maxResults->value());
    if (auto *cfg = group.config()) {
        cfg->syncNow();
    }
}

void NavidromeConfig::defaults()
{
    const QSignalBlocker blockServerUrl(m_serverUrl);
    const QSignalBlocker blockUsername(m_username);
    const QSignalBlocker blockPassword(m_password);
    const QSignalBlocker blockTriggerWord(m_triggerWord);
    const QSignalBlocker blockPlayerCommand(m_playerCommand);
    const QSignalBlocker blockScrobble(m_scrobble);
    const QSignalBlocker blockMaxResults(m_maxResults);

    m_serverUrl->clear();
    m_username->clear();
    m_password->clear();
    m_triggerWord->setText(QString::fromLatin1(DefaultTriggerWord));
    m_playerCommand->clear();
    m_scrobble->setChecked(true);
    m_maxResults->setValue(DefaultMaxResults);
}

K_PLUGIN_CLASS_WITH_JSON(NavidromeConfig, "kcm_krunner_navidrome.json")

#include "navidromeconfig.moc"
