#pragma once

#include <QStackedWidget>

namespace dusktune {

// Size hints come from the visible page only. A QStackedWidget takes the largest of all pages,
// so a page that isn't shown could make the whole window taller.
class SinglePageStackedWidget : public QStackedWidget
{
    Q_OBJECT

public:
    explicit SinglePageStackedWidget(QWidget* parent = nullptr);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
};

}
