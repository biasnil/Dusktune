#pragma once

#include <QWidget>

#include <memory>

namespace dusktune::sync {

class SyncService;

// The Sync page's card and everything it opens: pairing, the plan, progress and result.
class SyncSection : public QWidget
{
    Q_OBJECT

public:
    explicit SyncSection(SyncService& service, QWidget* parent = nullptr);
    ~SyncSection() override;

    void refreshIcons(bool dark); // the theme changed

protected:
    void showEvent(QShowEvent* event) override;

private:
    struct Private;
    std::unique_ptr<Private> d;
};

}
