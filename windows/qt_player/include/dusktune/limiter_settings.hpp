#pragma once

class QVBoxLayout;

namespace dusktune {

class Limiter;

// Applies the saved setting (on by default) to `limiter`, and saves it when the switch is used.
void AddLimiterCard(QVBoxLayout* page, Limiter& limiter);

}
