// SPDX-License-Identifier: LGPL-2.1-or-later

#include "TemplateTranslationService.h"

#include <QTranslator>

#include <Base/ServiceProvider.h>
#include <Gui/Language/Translator.h>
#include <Mod/TechDraw/App/TemplateTranslator.h>

namespace
{
class TemplateTranslationService final: public TechDraw::TemplateTranslationService
{
public:
    QString translate(const QString& key, std::string_view localeId) const override
    {
        if (localeId == TechDraw::PseudoTemplateLocale) {
            static const auto translator = Gui::Translator::createPseudoTranslator();
            return translator->translate("TechDraw::TemplateTranslator", key.toUtf8().constData());
        }

        const auto* locale = TechDraw::findTemplateLocale(localeId);
        if (!locale || !locale->catalogSuffix) {
            return key;
        }

        // Do not install this translator: the drawing language is independent of the UI language.
        QTranslator translator;
        if (!translator.load(QStringLiteral(":/translations/TechDraw_%1.qm")
                                 .arg(QString::fromLatin1(locale->catalogSuffix)))) {
            return key;
        }
        const QString translated =
            translator.translate("TechDraw::TemplateTranslator", key.toUtf8().constData());
        return translated.isEmpty() ? key : translated;
    }
};
}  // namespace

void TechDrawGui::registerTemplateTranslationService()
{
    static TemplateTranslationService service;
    Base::registerServiceImplementation<TechDraw::TemplateTranslationService>(&service);
}
