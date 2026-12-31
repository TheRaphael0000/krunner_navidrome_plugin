#include "navidromeconfig.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QFormLayout>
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

    auto *playerWidget = new QWidget(widget());
    auto *playerLayout = new QVBoxLayout(playerWidget);
    playerLayout->setContentsMargins({});
    m_playerDefault = new QRadioButton(i18n("System default"), playerWidget);
    m_playerMpv = new QRadioButton(QStringLiteral("mpv --replaygain=album"), playerWidget);
    m_playerCustom = new QRadioButton(i18n("Custom command"), playerWidget);
    m_playerDefault->setChecked(true);
    playerLayout->addWidget(m_playerDefault);
    playerLayout->addWidget(m_playerMpv);
    playerLayout->addWidget(m_playerCustom);
    layout->addRow(i18n("Player:"), playerWidget);

    m_playerCommand = new QLineEdit(widget());
    m_playerCommand->setPlaceholderText(i18n("Command (stream URLs are appended)"));
    m_playerCommand->setEnabled(false);
    layout->addRow(i18n("Player command:"), m_playerCommand);

    m_maxResults = new QSpinBox(widget());
    m_maxResults->setRange(1, 50);
    m_maxResults->setValue(DefaultMaxResults);
    layout->addRow(i18n("Max results:"), m_maxResults);

    m_scrobble = new QCheckBox(i18n("Report playback & scrobble (mpv only)"), widget());
    m_scrobble->setChecked(true);
    layout->addRow(QString(), m_scrobble);

    m_radioEnabled = new QCheckBox(i18n("Song radio: append similar songs when the last song starts (mpv only)"), widget());
    m_radioEnabled->setChecked(true);
    layout->addRow(QString(), m_radioEnabled);

    m_radioCount = new QSpinBox(widget());
    m_radioCount->setRange(0, 50);
    m_radioCount->setValue(10);
    layout->addRow(i18n("Radio songs to append:"), m_radioCount);

    m_radioSeed = new QComboBox(widget());
    m_radioSeed->addItems({i18n("Song"), i18n("Album"), i18n("Artist")});
    layout->addRow(i18n("Song radio seed:"), m_radioSeed);

    m_coverArt = new QCheckBox(i18n("Cover art icons"), widget());
    m_coverArt->setChecked(true);
    layout->addRow(QString(), m_coverArt);

    m_radioMinAlbumSongs = new QSpinBox(widget());
    m_radioMinAlbumSongs->setRange(0, 50);
    m_radioMinAlbumSongs->setValue(5);
    m_radioMinAlbumSongs->setToolTip(i18n("Radio batches skip songs from albums with fewer songs than this. 0 disables."));
    layout->addRow(i18n("Radio: skip songs from albums with < songs:"), m_radioMinAlbumSongs);

    const auto markChanged = [this]() {
        markAsChanged();
    };
    connect(m_serverUrl, &QLineEdit::textChanged, this, markChanged);
    connect(m_username, &QLineEdit::textChanged, this, markChanged);
    connect(m_password, &QLineEdit::textChanged, this, markChanged);
    connect(m_triggerWord, &QLineEdit::textChanged, this, markChanged);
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
        markAsChanged();
    });
    connect(m_radioCount, &QSpinBox::valueChanged, this, markChanged);
    connect(m_radioSeed, &QComboBox::currentIndexChanged, this, markChanged);
    connect(m_radioMinAlbumSongs, &QSpinBox::valueChanged, this, markChanged);
    connect(m_coverArt, &QCheckBox::toggled, this, markChanged);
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
    const QSignalBlocker blockPlayerDefault(m_playerDefault);
    const QSignalBlocker blockPlayerMpv(m_playerMpv);
    const QSignalBlocker blockPlayerCustom(m_playerCustom);
    const QSignalBlocker blockScrobble(m_scrobble);
    const QSignalBlocker blockRadioEnabled(m_radioEnabled);
    const QSignalBlocker blockRadioCount(m_radioCount);
    const QSignalBlocker blockRadioSeed(m_radioSeed);
    const QSignalBlocker blockCoverArt(m_coverArt);
    const QSignalBlocker blockDedupeMaxSongs(m_radioMinAlbumSongs);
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
    m_radioCount->setValue(group.readEntry("RadioCount", 10));
    m_radioCount->setEnabled(m_radioEnabled->isChecked());
    m_coverArt->setChecked(group.readEntry("CoverArtEnabled", true));
    m_radioSeed->setCurrentIndex(qBound(0, group.readEntry("RadioSeedType", 0), 2));
    m_radioMinAlbumSongs->setValue(group.readEntry("RadioMinAlbumSongs", 5));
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
    group.writeEntry("RadioEnabled", m_radioEnabled->isChecked());
    group.writeEntry("RadioCount", m_radioCount->value());
    group.writeEntry("CoverArtEnabled", m_coverArt->isChecked());
    group.writeEntry("RadioSeedType", m_radioSeed->currentIndex());
    group.writeEntry("RadioMinAlbumSongs", m_radioMinAlbumSongs->value());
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
    const QSignalBlocker blockRadioCount(m_radioCount);
    const QSignalBlocker blockRadioSeed(m_radioSeed);
    const QSignalBlocker blockCoverArt(m_coverArt);
    const QSignalBlocker blockDedupeMaxSongs(m_radioMinAlbumSongs);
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
    m_radioCount->setValue(10);
    m_radioCount->setEnabled(true);
    m_coverArt->setChecked(true);
    m_radioSeed->setCurrentIndex(0);
    m_radioMinAlbumSongs->setValue(5);
    m_maxResults->setValue(DefaultMaxResults);
}

K_PLUGIN_CLASS_WITH_JSON(NavidromeConfig, "kcm_krunner_navidrome.json")

#include "navidromeconfig.moc"
