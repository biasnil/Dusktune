#pragma once

#include <QWidget>

class QAbstractButton;
class QLabel;
class QPushButton;

namespace dusktune {

// Sound > Headphones. Remembers its choice in the settings;
// the owner passes profileId() on to the audio engine at profileChanged().
class HeadphoneSection : public QWidget
{
    Q_OBJECT

public:
    explicit HeadphoneSection(QWidget* parent = nullptr);

    QString profileId() const; // see ParseHeadphoneProfile(); empty = off

    // Empty turns the correction off; the model stays listed.
    // Fires profileChanged() only if profileId() is now different.
    void setProfileId(const QString& id);

signals:
    void profileChanged();

private:
    void set(const QString& model, bool on);
    void pick();
    void refresh();

    QString m_model; // the chosen one's id, kept while the correction is off
    bool m_on = false;
    QAbstractButton* m_switch = nullptr;
    QLabel* m_name = nullptr;
    QLabel* m_source = nullptr;
    QPushButton* m_chooseButton = nullptr;
    QPushButton* m_clearButton = nullptr;
};

}
