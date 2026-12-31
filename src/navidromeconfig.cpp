#include "navidromeconfig.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWidget>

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
    auto *layout = new QVBoxLayout(widget());
    layout->setContentsMargins({});
    layout->setSpacing(12);

    auto *serverGroup = new QGroupBox(i18n("Navidrome server"), widget());
    auto *serverLayout = new QFormLayout(serverGroup);
    m_serverUrl = new QLineEdit(serverGroup);
    m_serverUrl->setPlaceholderText(QStringLiteral("https://music.example.com"));
    serverLayout->addRow(i18n("Server URL:"), m_serverUrl);
    m_username = new QLineEdit(serverGroup);
    serverLayout->addRow(i18n("Username:"), m_username);
    m_password = new QLineEdit(serverGroup);
    m_password->setEchoMode(QLineEdit::Password);
    serverLayout->addRow(i18n("Password:"), m_password);
    layout->addWidget(serverGroup);

    auto *searchGroup = new QGroupBox(i18n("Search"), widget());
    auto *searchLayout = new QFormLayout(searchGroup);
    m_triggerWord = new QLineEdit(searchGroup);
    m_triggerWord->setPlaceholderText(QString::fromLatin1(DefaultTriggerWord));
    searchLayout->addRow(i18n("Trigger word:"), m_triggerWord);
    m_maxResults = new QSpinBox(searchGroup);
    m_maxResults->setRange(1, 50);
    m_maxResults->setValue(DefaultMaxResults);
    searchLayout->addRow(i18n("Max results:"), m_maxResults);
    m_coverArt = new QCheckBox(i18n("Cover art icons"), searchGroup);
    m_coverArt->setChecked(true);
    searchLayout->addRow(QString(), m_coverArt);
    layout->addWidget(searchGroup);

    auto *triggerGroup = new QGroupBox(i18n("Trigger modes"), widget());
    auto *triggerLayout = new QVBoxLayout(triggerGroup);
    m_triggerExamples = new QLabel(triggerGroup);
    triggerLayout->addWidget(m_triggerExamples);
    layout->addWidget(triggerGroup);

    auto *playerGroup = new QGroupBox(i18n("Player"), widget());
    auto *playerFormLayout = new QFormLayout(playerGroup);
    auto *playerWidget = new QWidget(playerGroup);
    auto *playerLayout = new QVBoxLayout(playerWidget);
    playerLayout->setContentsMargins({});
    m_playerDefault = new QRadioButton(i18n("System default"), playerWidget);
    m_playerMpv = new QRadioButton(QStringLiteral("mpv --replaygain=album"), playerWidget);
    m_playerCustom = new QRadioButton(i18n("Custom command"), playerWidget);
    m_playerDefault->setChecked(true);
    playerLayout->addWidget(m_playerDefault);
    playerLayout->addWidget(m_playerMpv);
    playerLayout->addWidget(m_playerCustom);
    playerFormLayout->addRow(playerWidget);
    m_playerCommand = new QLineEdit(playerGroup);
    m_playerCommand->setPlaceholderText(i18n("Command (stream URLs are appended)"));
    m_playerCommand->setEnabled(false);
    playerFormLayout->addRow(i18n("Command:"), m_playerCommand);
    layout->addWidget(playerGroup);

    auto *playbackGroup = new QGroupBox(i18n("Playback reporting & song radio (mpv only)"), widget());
    auto *playbackLayout = new QFormLayout(playbackGroup);
    m_scrobble = new QCheckBox(i18n("Report playback & scrobble"), playbackGroup);
    m_scrobble->setChecked(true);
    playbackLayout->addRow(QString(), m_scrobble);
    m_radioEnabled = new QCheckBox(i18n("Append similar songs when the last song starts"), playbackGroup);
    m_radioEnabled->setChecked(true);
    playbackLayout->addRow(QString(), m_radioEnabled);
    m_radioCount = new QSpinBox(playbackGroup);
    m_radioCount->setRange(0, 50);
    m_radioCount->setValue(10);
    playbackLayout->addRow(i18n("Radio songs to append:"), m_radioCount);
    m_radioSeed = new QComboBox(playbackGroup);
    m_radioSeed->addItems({i18n("Song"), i18n("Album"), i18n("Artist")});
    playbackLayout->addRow(i18n("Song radio seed:"), m_radioSeed);
    m_radioExcludePlayed = new QCheckBox(i18n("Don't repeat already played songs"), playbackGroup);
    m_radioExcludePlayed->setChecked(true);
    playbackLayout->addRow(QString(), m_radioExcludePlayed);
    layout->addWidget(playbackGroup);

    layout->addStretch();



    const auto markChanged = [this]() {
        markAsChanged();
    };
    connect(m_serverUrl, &QLineEdit::textChanged, this, markChanged);
    connect(m_username, &QLineEdit::textChanged, this, markChanged);
    connect(m_password, &QLineEdit::textChanged, this, markChanged);
    connect(m_triggerWord, &QLineEdit::textChanged, this, markChanged);
    connect(m_triggerWord, &QLineEdit::textChanged, this, [this]() {
        updateTriggerExamples();
    });
    connect(m_playerCommand, &QLineEdit::textChanged, this, markChanged);
    // Preset radios fill (and lock) the command; Custom unlocks it for editing.
    const auto selectPreset = [this](QRadioButton *radio, const QString &command) {
        connect(radio, &QRadioButton::toggled, this, [this, command](bool checked) {
            if (!checked) {
                return;
            }
            const QSignalBlocker block(m_playerCommand);
            m_playerCommand->setText(command);
            m_playerCommand->setEnabled(false);
            markAsChanged();
        });
    };
    selectPreset(m_playerDefault, QString());
    selectPreset(m_playerMpv, QStringLiteral("mpv --replaygain=album"));
    connect(m_playerCustom, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked) {
            m_playerCommand->setEnabled(true);
            markAsChanged();
        }
    });
    connect(m_scrobble, &QCheckBox::toggled, this, markChanged);
    connect(m_radioEnabled, &QCheckBox::toggled, this, [this](bool checked) {
        m_radioCount->setEnabled(checked);
        m_radioSeed->setEnabled(checked);
        m_radioExcludePlayed->setEnabled(checked);
        markAsChanged();
    });
    connect(m_radioExcludePlayed, &QCheckBox::toggled, this, markChanged);
    connect(m_radioCount, &QSpinBox::valueChanged, this, markChanged);
    connect(m_radioSeed, &QComboBox::currentIndexChanged, this, markChanged);
    connect(m_coverArt, &QCheckBox::toggled, this, markChanged);
    connect(m_maxResults, &QSpinBox::valueChanged, this, markChanged);

    updateTriggerExamples();
}

void NavidromeConfig::updateTriggerExamples()
{
    QString trigger = m_triggerWord->text().trimmed().toLower();
    if (trigger.isEmpty()) {
        trigger = QString::fromLatin1(DefaultTriggerWord);
    }
    const QString x = trigger.toHtmlEscaped();
    const QString term = i18n("&lt;search term&gt;");
    const auto line = [&x, &term](const QString &suffix, const QString &description) {
        return QStringLiteral("<b>%1%2</b> %3 — %4").arg(x, suffix.toHtmlEscaped(), term, description.toHtmlEscaped());
    };
    m_triggerExamples->setText(QStringList{
                                   line(QString(), i18n("songs, albums, artists, playlists")),
                                   line(QStringLiteral("s"), i18n("songs only")),
                                   line(QStringLiteral("l"), i18n("albums only")),
                                   line(QStringLiteral("a"), i18n("artists only")),
                                   line(QStringLiteral("p"), i18n("playlists only")),
                                   line(QStringLiteral("r"), i18n("all, radio playback")),
                                   line(QStringLiteral("sr"), i18n("song radio")),
                                   line(QStringLiteral("lr"), i18n("album radio")),
                                   line(QStringLiteral("ar"), i18n("artist radio")),
                                   line(QStringLiteral("pr"), i18n("playlist radio")),
                               }
                                   .join(QStringLiteral("<br/>")));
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
    const QSignalBlocker blockPlayerDefault(m_playerDefault);
    const QSignalBlocker blockPlayerMpv(m_playerMpv);
    const QSignalBlocker blockPlayerCustom(m_playerCustom);
    const QSignalBlocker blockScrobble(m_scrobble);
    const QSignalBlocker blockRadioEnabled(m_radioEnabled);
    const QSignalBlocker blockRadioExcludePlayed(m_radioExcludePlayed);
    const QSignalBlocker blockRadioCount(m_radioCount);
    const QSignalBlocker blockRadioSeed(m_radioSeed);
    const QSignalBlocker blockCoverArt(m_coverArt);
    const QSignalBlocker blockMaxResults(m_maxResults);

    m_serverUrl->setText(group.readEntry("ServerUrl", QString()));
    m_username->setText(group.readEntry("Username", QString()));
    m_password->setText(group.readEntry("Password", QString()));
    m_triggerWord->setText(group.readEntry("TriggerWord", QString::fromLatin1(DefaultTriggerWord)));

    const QString playerCommand = group.readEntry("PlayerCommand", QString());
    const QString program = QFileInfo(playerCommand.section(QLatin1Char(' '), 0, 0)).fileName().toLower();
    if (playerCommand.isEmpty()) {
        m_playerDefault->setChecked(true);
    } else if (program == QLatin1String("mpv")) {
        m_playerMpv->setChecked(true);
    } else {
        m_playerCustom->setChecked(true);
    }
    m_playerCommand->setText(playerCommand);
    m_playerCommand->setEnabled(m_playerCustom->isChecked());
    m_scrobble->setChecked(group.readEntry("Scrobble", true));
    m_radioEnabled->setChecked(group.readEntry("RadioEnabled", true));
    m_radioExcludePlayed->setChecked(group.readEntry("RadioExcludePlayed", true));
    m_radioCount->setValue(group.readEntry("RadioCount", 10));
    m_radioCount->setEnabled(m_radioEnabled->isChecked());
    m_radioSeed->setEnabled(m_radioEnabled->isChecked());
    m_radioExcludePlayed->setEnabled(m_radioEnabled->isChecked());
    m_coverArt->setChecked(group.readEntry("CoverArtEnabled", true));
    m_radioSeed->setCurrentIndex(qBound(0, group.readEntry("RadioSeedType", 0), 2));
    m_maxResults->setValue(group.readEntry("MaxResults", DefaultMaxResults));
    updateTriggerExamples();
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
    group.writeEntry("RadioEnabled", m_radioEnabled->isChecked());
    group.writeEntry("RadioExcludePlayed", m_radioExcludePlayed->isChecked());
    group.writeEntry("RadioCount", m_radioCount->value());
    group.writeEntry("CoverArtEnabled", m_coverArt->isChecked());
    group.writeEntry("RadioSeedType", m_radioSeed->currentIndex());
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
    const QSignalBlocker blockPlayerDefault(m_playerDefault);
    const QSignalBlocker blockPlayerMpv(m_playerMpv);
    const QSignalBlocker blockPlayerCustom(m_playerCustom);
    const QSignalBlocker blockScrobble(m_scrobble);
    const QSignalBlocker blockRadioEnabled(m_radioEnabled);
    const QSignalBlocker blockRadioExcludePlayed(m_radioExcludePlayed);
    const QSignalBlocker blockRadioCount(m_radioCount);
    const QSignalBlocker blockRadioSeed(m_radioSeed);
    const QSignalBlocker blockCoverArt(m_coverArt);
    const QSignalBlocker blockMaxResults(m_maxResults);

    m_serverUrl->clear();
    m_username->clear();
    m_password->clear();
    m_triggerWord->setText(QString::fromLatin1(DefaultTriggerWord));
    m_playerDefault->setChecked(true);
    m_playerCommand->clear();
    m_playerCommand->setEnabled(false);
    m_scrobble->setChecked(true);
    m_radioEnabled->setChecked(true);
    m_radioExcludePlayed->setChecked(true);
    m_radioCount->setValue(10);
    m_radioCount->setEnabled(true);
    m_radioSeed->setEnabled(true);
    m_radioExcludePlayed->setEnabled(true);
    m_coverArt->setChecked(true);
    m_radioSeed->setCurrentIndex(0);
    m_maxResults->setValue(DefaultMaxResults);
    updateTriggerExamples();
}

K_PLUGIN_CLASS_WITH_JSON(NavidromeConfig, "kcm_krunner_navidrome.json")

#include "navidromeconfig.moc"
