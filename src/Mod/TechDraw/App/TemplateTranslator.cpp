// SPDX - License - Identifier: LGPL - 2.1 - or -later
/****************************************************************************
 *                                                                          *
 *   Copyright (c) 2025 Pierre-Louis Boyer                                  *
 *                                                                          *
 *   This file is part of FreeCAD.                                          *
 *                                                                          *
 *   FreeCAD is free software: you can redistribute it and/or modify it     *
 *   under the terms of the GNU Lesser General Public License as            *
 *   published by the Free Software Foundation, either version 2.1 of the   *
 *   License, or (at your option) any later version.                        *
 *                                                                          *
 *   FreeCAD is distributed in the hope that it will be useful, but         *
 *   WITHOUT ANY WARRANTY; without even the implied warranty of             *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU       *
 *   Lesser General Public License for more details.                        *
 *                                                                          *
 *   You should have received a copy of the GNU Lesser General Public       *
 *   License along with FreeCAD. If not, see                                *
 *   <https://www.gnu.org/licenses/>.                                       *
 *                                                                          *
 ***************************************************************************/

#include "PreCompiled.h"

#include <algorithm>
#include <utility>

#include "TemplateTranslator.h"
#include <Base/ServiceProvider.h>

namespace TechDraw
{
namespace
{
constexpr TemplateLocale locales[] = {
    {DefaultTemplateLocale, "English", nullptr},
    {"af", "Afrikaans"},
    {"ca", "Català"},
    {"da", "Dansk"},
    {"de", "Deutsch"},
    {"es-ES", "Español"},
    {"eu", "Euskara"},
    {"fil", "Filipino"},
    {"fr", "Français"},
    {"gl", "Galego"},
    {"hr", "Hrvatski"},
    {"id", "Indonesia"},
    {"it", "Italiano"},
    {"lt", "Lietuvių"},
    {"hu", "Magyar"},
    {"nl", "Nederlands"},
    {"no", "Norsk bokmål"},
    {"pl", "Polski"},
    {"pt-PT", "Português"},
    {"ro", "Română"},
    {"sk", "Slovenčina"},
    {"sl", "Slovenščina"},
    {"sr-CS", "Srpski"},
    {"fi", "Suomi"},
    {"sv", "Svenska"},
    {"kab", "Taqbaylit"},
    {"vi", "Tiếng Việt"},
    {"tr", "Türkçe"},
    {"val-ES", "Valencian"},
    {"cs", "Čeština"},
    {"el", "Ελληνικά"},
    {"be", "Беларуская"},
    {"bg", "Български"},
    {"ru", "Русский"},
    {"sr", "Српски"},
    {"uk", "Українська"},
    {"ar", "العربية"},
    {"ka", "ქართული"},
    {"ja", "日本語"},
    {"zh-CN", "简体中文"},
    {"zh-TW", "繁體中文"},
    {"ko", "한국어"},
    {PseudoTemplateLocale, "English (Pseudo A)", nullptr},
};

// Frozen indices from the old property and preference, independent of dropdown order.
constexpr const char* legacyLocaleIds[] = {
    "en", "af", "ca", "da", "de", "es-ES", "eu", "fil", "fr", "gl", "hr", "id", "it",
    "lt", "hu", "nl", "no", "pl", "pt-PT", "ro", "sk", "sl", "sr-CS", "fi", "sv", "kab",
    "vi", "tr", "val-ES", "cs", "el", "be", "bg", "ru", "sr", "uk", "ar", "ka", "ja",
    "zh-CN", "zh-TW", "ko", "en-XA",
};
}  // namespace

std::span<const TemplateLocale> templateLocales()
{
    return locales;
}

const TemplateLocale* findTemplateLocale(std::string_view id)
{
    const auto it = std::ranges::find(locales, id, &TemplateLocale::id);
    return it == std::end(locales) ? nullptr : it;
}

const char* legacyTemplateLocale(long index)
{
    return index >= 0 && std::cmp_less(index, std::size(legacyLocaleIds))
        ? legacyLocaleIds[index] : DefaultTemplateLocale;
}

const char* legacyTemplateLocale(std::string_view label)
{
    // Custom enums saved these labels verbatim. Preserve them as aliases if renamed.
    const auto it = std::ranges::find(locales, label, &TemplateLocale::label);
    return it == std::end(locales) ? DefaultTemplateLocale : it->id;
}

QString TemplateTranslator::translate(const QString& key, std::string_view localeId) const
{
    if (auto* service = Base::provideService<TemplateTranslationService>()) {
        return service->translate(key, localeId);
    }
    return key;
}

QStringList TemplateTranslator::getAllKeys() const
{
    static const char* const keys[] = {
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Scale:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Sheet:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Title, supplementary title:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Title:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Issue date:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Created by:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Approved by:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Drawing number:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Part Material:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Revision:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "General tolerances:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Owner:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Document type:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Responsible department:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Document status:"),
        QT_TRANSLATE_NOOP("TechDraw::TemplateTranslator", "Language:"),
    };
    QStringList result;
    for (const char* key : keys) {
        result.append(QString::fromUtf8(key));
    }
    return result;
}

}  // namespace TechDraw
