#pragma once

#include <QListWidget>

namespace dusktune {

// A wrapping grid of cards exactly as tall as its rows, never scrolling itself,
// so several can share one scrolling page (the Playlists tab).
class CardListWidget : public QListWidget
{
public:
    // gridSize: the whole cell, text included.
    CardListWidget(const QSize& iconSize, const QSize& gridSize, QWidget* parent = nullptr);

    // The item's text is two lines: name, details.
    void addCard(QListWidgetItem* item);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void updateGeometries() override;
};

}
