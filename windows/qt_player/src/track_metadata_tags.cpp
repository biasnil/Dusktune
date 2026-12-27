#include "dusktune/track_metadata_tags.hpp"

#include <taglib/fileref.h>
#include <taglib/tpropertymap.h>
#include <taglib/tstring.h>

namespace dusktune {

namespace {

QString ToQString(const TagLib::String& s)
{
    return QString::fromStdWString(s.toWString());
}

TagLib::String ToTagString(const QString& s)
{
    return TagLib::String(s.toStdWString());
}

}

QMap<QString, QString> ReadAllTags(const QString& path)
{
    QMap<QString, QString> result;

    // The char* overload breaks on non-ASCII names on Windows; elsewhere it takes UTF-8.
#ifdef _WIN32
    std::wstring pathW = path.toStdWString();
    TagLib::FileRef file(pathW.c_str());
#else
    TagLib::FileRef file(path.toUtf8().constData());
#endif
    if (file.isNull() || !file.tag())
    {
        return result;
    }

    TagLib::PropertyMap properties = file.file()->properties();
    for (auto it = properties.begin(); it != properties.end(); ++it)
    {
        QString key = ToQString(it->first);
        QStringList values;
        for (const auto& value : it->second)
        {
            values << ToQString(value);
        }
        result[key] = values.join("; ");
    }
    return result;
}

bool WriteAllTags(const QString& path, const QMap<QString, QString>& tags)
{
    // As in ReadAllTags(): char* breaks on non-ASCII names on Windows.
#ifdef _WIN32
    std::wstring pathW = path.toStdWString();
    TagLib::FileRef file(pathW.c_str());
#else
    TagLib::FileRef file(path.toUtf8().constData());
#endif
    if (file.isNull() || !file.file())
    {
        return false;
    }

    TagLib::PropertyMap properties;
    for (auto it = tags.constBegin(); it != tags.constEnd(); ++it)
    {
        // ReadAllTags() joined them: split again, or several values would become one.
        const QStringList parts = it.value().split("; ", Qt::SkipEmptyParts);
        TagLib::StringList values;
        if (parts.isEmpty())
        {
            values.append(ToTagString(it.value()));
        }
        else
        {
            for (const QString& part : parts)
            {
                values.append(ToTagString(part));
            }
        }
        properties.replace(ToTagString(it.key()), values);
    }

    file.file()->setProperties(properties);
    return file.save();
}

}
