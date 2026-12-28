#pragma once

#include <KCModule>

class QCheckBox;
class QLineEdit;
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

    QLineEdit *m_serverUrl = nullptr;
    QLineEdit *m_username = nullptr;
    QLineEdit *m_password = nullptr;
    QLineEdit *m_triggerWord = nullptr;
    QLineEdit *m_playerCommand = nullptr;
    QCheckBox *m_scrobble = nullptr;
    QSpinBox *m_maxResults = nullptr;
};
