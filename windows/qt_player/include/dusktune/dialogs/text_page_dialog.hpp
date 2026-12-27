#pragma once

#include <QDialog>

namespace dusktune {

// A read-only Markdown page; links open in the browser.
class TextPageDialog : public QDialog
{
public:
    TextPageDialog(const QString& title, const QString& markdown, QWidget* parent = nullptr);
};

}
