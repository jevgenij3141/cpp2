#pragma once

#include <QFileInfo>
#include <QStringList>

enum class Language { Plain, Cpp, Php, JavaScript, Html };

inline Language languageForPath(const QString &path) {
    const auto suffix = QFileInfo(path).suffix().toLower();
    static const QStringList cpp{"c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx", "ipp", "tpp", "ixx", "cppm"};
    static const QStringList php{"php", "phtml", "php3", "php4", "php5", "php7", "php8"};
    if (cpp.contains(suffix)) return Language::Cpp;
    if (php.contains(suffix)) return Language::Php;
    if (suffix == "js" || suffix == "mjs" || suffix == "cjs") return Language::JavaScript;
    if (suffix == "html" || suffix == "htm" || suffix == "xhtml") return Language::Html;
    return Language::Plain;
}
