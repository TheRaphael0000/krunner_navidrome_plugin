#pragma once

#include <KCModule>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QSpinBox;
class KConfigGroup;

/**
 * Settings module for the Navidrome KRunner plugin.
 * Reads/writes the runner's config group in ~/.config/krunnerrc:
 * [Runners][krunner_navidrome]
 */
class NavidromeConfig : public KCModule
{
    Q_OBJECT

public:
    explicit NavidromeConfig(QObject *parent, const KPluginMetaData &data);

    void load() override;
    void save() override;
    void defaults() override;

private:
    KConfigGroup configGroup() const;
    void updateTriggerExamples();

    QLineEdit *m_serverUrl = nullptr;
    QLineEdit *m_username = nullptr;
    QLineEdit *m_password = nullptr;
    QLineEdit *m_triggerWord = nullptr;
    QLabel *m_triggerExamples = nullptr;
    QLineEdit *m_playerCommand = nullptr;
    QRadioButton *m_playerDefault = nullptr;
    QRadioButton *m_playerMpv = nullptr;
    QRadioButton *m_playerCustom = nullptr;
    QCheckBox *m_scrobble = nullptr;
    QCheckBox *m_radioEnabled = nullptr;
    QCheckBox *m_radioExcludePlayed = nullptr;
    QCheckBox *m_coverArt = nullptr;
    QComboBox *m_radioSeed = nullptr;
    QSpinBox *m_radioCount = nullptr;
    QSpinBox *m_maxResults = nullptr;
};
