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
#ifndef TECHDRAW_TEMPLATETRANSLATOR_H
#define TECHDRAW_TEMPLATETRANSLATOR_H

#include <span>
#include <string_view>
#include <QString>
#include <QStringList>

#include <Mod/TechDraw/TechDrawGlobal.h>

namespace TechDraw
{

inline constexpr auto DefaultTemplateLocale = "en";
inline constexpr auto PseudoTemplateLocale = "en-XA";

struct TemplateLocale
{
    const char* id;
    const char* label;
    const char* catalogSuffix = id;
};

TechDrawExport std::span<const TemplateLocale> templateLocales();
TechDrawExport const TemplateLocale* findTemplateLocale(std::string_view id);
TechDrawExport const char* legacyTemplateLocale(long index);
TechDrawExport const char* legacyTemplateLocale(std::string_view label);

class TechDrawExport TemplateTranslationService
{
public:
    virtual ~TemplateTranslationService() = default;
    // Return the English source text when the requested catalog has no translation.
    virtual QString translate(const QString& key, std::string_view localeId) const = 0;
};

class TemplateTranslator
{
public:
    QString translate(const QString& key, std::string_view localeId) const;
    QStringList getAllKeys() const;

};

}  // namespace TechDraw

#endif  // TECHDRAW_TEMPLATETRANSLATOR_H
