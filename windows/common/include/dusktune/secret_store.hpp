#pragma once

#include <QString>

namespace dusktune {

// Wraps a secret for Dusktune.ini. On Windows DPAPI ties it to the user's account; elsewhere it is stored as is.
// UnprotectSecret() also accepts a plain value, as older Dusktune.ini files have.
QString ProtectSecret(const QString& plainText);
QString UnprotectSecret(const QString& storedValue);

}
