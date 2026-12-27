#pragma once

#include "dusktune/headphone_profiles.hpp"

#include <QDialog>

class QLabel;
class QLineEdit;
class QListView;
class QModelIndex;

namespace dusktune {

class HeadphoneListModel;

// A model measured by several sources is listed once per source.
class HeadphonePickerDialog : public QDialog
{
    Q_OBJECT

public:
    explicit HeadphonePickerDialog(const QString& currentId, QWidget* parent = nullptr);

    QString chosenId() const { return m_chosenId; } // empty = closed without a choice

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // arrow keys in the search box move the list

private:
    void search(const QString& query);
    void choose(const QModelIndex& index);

    QVector<HeadphoneEntry> m_entries;
    QString m_currentId;
    QString m_chosenId;
    HeadphoneListModel* m_model = nullptr;
    QLineEdit* m_search = nullptr;
    QListView* m_list = nullptr;
    QLabel* m_empty = nullptr;
    QLabel* m_count = nullptr;
};

}
