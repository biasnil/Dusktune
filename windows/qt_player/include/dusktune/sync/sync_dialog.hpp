#pragma once

#include <QDialog>
#include <QSet>

#include "dusktune/sync/sync_types.hpp"

class QLabel;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;

namespace dusktune::sync {

class PlanList;
class PlanModel;

// One sync from start to end. It only shows; the Sync card tells it what happens and passes on the choices.
class SyncDialog : public QDialog
{
    Q_OBJECT

public:
    explicit SyncDialog(QWidget* parent = nullptr);

    void setPeerName(const QString& name);
    void beginNew(); // forgets the ticks and numbers of the last sync
    void showPhase(SyncPhase phase, bool startedHere);
    void showPlan(const Plan& plan);
    void showProgress(const Progress& progress);
    void showResult(const SyncResult& result);

signals:
    void copyRequested(const QSet<QString>& ids);
    void skipRequested(const QSet<QString>& ids);
    void stopRequested();
    void againRequested();
    void resultRead();

protected:
    void done(int result) override;

private:
    enum Page { Waiting, Planning, Copying, Result };
    struct Direction
    {
        QLabel* heading;
        QProgressBar* bar;
        QLabel* numbers;
        QLabel* title;
        QLabel* failed;
    };

    QWidget* buildWaitingPage();
    QWidget* buildPlanPage();
    QWidget* buildCopyPage();
    QWidget* buildResultPage();
    Direction addDirection(QVBoxLayout* page);
    void updatePlanTexts();
    void copy();
    void askToDrop(const QSet<QString>& ids);
    void applyStyle();
    static void showDirection(const Direction& d, int done, int failed, int total, qint64 bytes, qint64 of, const QString& title);

    QString m_name;
    QStackedWidget* m_pages;

    QLabel* m_waitingTitle = nullptr;
    QLabel* m_waitingText = nullptr;

    PlanModel* m_model;
    Plan m_plan; // without its songs
    bool m_hasPlan = false;
    bool m_sent = false; // Copy was pressed: once is enough
    QLabel* m_planTitle = nullptr;
    QLabel* m_planSummary = nullptr;
    PlanList* m_list = nullptr;
    QWidget* m_noList = nullptr; // keeps the list's place when there is none
    QLabel* m_planNotes = nullptr;
    QLabel* m_space = nullptr;
    QPushButton* m_dropUnticked = nullptr;
    QPushButton* m_copy = nullptr;

    QLabel* m_copyTitle = nullptr;
    QLabel* m_copyText = nullptr;
    Direction m_here{};
    Direction m_there{};
    QPushButton* m_hide = nullptr;

    QLabel* m_resultTitle = nullptr;
    QVBoxLayout* m_resultLines = nullptr;
    QPushButton* m_again = nullptr;
    QPushButton* m_resultDone = nullptr;
};

// "12 songs were copied to this PC." and so on, one a line; the last lines of a failed sync say why.
QStringList ResultLines(const SyncResult& result, const QString& name);
QString ResultTitle(const SyncResult& result);
double CopyFraction(int done, int failed, int total, qint64 bytes, qint64 of); // 0 to 1

}
