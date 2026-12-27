#include "dusktune/widgets/single_page_stacked_widget.hpp"

namespace dusktune {

SinglePageStackedWidget::SinglePageStackedWidget(QWidget* parent) : QStackedWidget(parent)
{
    // The size hints change with the page, and layouts cache them.
    connect(this, &QStackedWidget::currentChanged, this, [this](int) {
        updateGeometry();
    });
}

QSize SinglePageStackedWidget::sizeHint() const
{
    return currentWidget() ? currentWidget()->sizeHint() : QStackedWidget::sizeHint();
}

QSize SinglePageStackedWidget::minimumSizeHint() const
{
    return currentWidget() ? currentWidget()->minimumSizeHint() : QStackedWidget::minimumSizeHint();
}

}
