#pragma once

#include <functional>

class QVBoxLayout;

namespace dusktune {

class KaraokeStage;

// Applies the saved settings to `stage`, which has to outlive the page.
// The result turns both off, for "Reset Effects".
std::function<void()> AddKaraokeCard(QVBoxLayout* page, KaraokeStage& stage);

}
