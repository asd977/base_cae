#pragma once
#ifndef TEMPLATEDIALOGHELPERS_H
#define TEMPLATEDIALOGHELPERS_H

#include "../core/CadBody.h"
#include "../core/CadDocument.h"
#include <GeometryWorkbench.h>
#include <ServiceRegistry.h>
#include <services/PreProcessingService.h>

#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLineEdit>
#include <QPainter>
#include <QSignalBlocker>
#include <QSizePolicy>
#include <QStyle>
#include <QVBoxLayout>
#include <QValidator>
#include <QWidget>

#include <cmath>

namespace TemplateDialogHelpers
{

inline void notifyTreeUpdated(const QString& uuid)
{
    if (auto* pre = ServiceRegistry::instance().getService<PreProcessingService>())
    {
        if (auto* workbench = dynamic_cast<GeometryWorkbench*>(pre))
            workbench->refreshTreePresentation(uuid);
    }
}

inline QLineEdit* makeLineEdit(const QString& text, QValidator* validator, QWidget* parent)
{
    auto* edit = new QLineEdit(text, parent);
    edit->setMinimumWidth(10);
    if (validator)
        edit->setValidator(validator);
    return edit;
}

inline QString formatCleanNumber(double value, int decimals = 2)
{
    if (!std::isfinite(value))
        return QStringLiteral("0");
    QString s = QString::number(value, 'f', decimals);
    if (s.contains(QLatin1Char('.')))
    {
        while (s.endsWith(QLatin1Char('0')))
            s.chop(1);
        if (s.endsWith(QLatin1Char('.')))
            s.chop(1);
    }
    if (s == QStringLiteral("-0"))
        s = QStringLiteral("0");
    return s;
}

inline QGroupBox* createCollapsibleGroup(const QString& title,
                                         QWidget* parent,
                                         QFormLayout*& outForm,
                                         bool startExpanded = false)
{
    auto* group = new QGroupBox(title, parent);
    group->setCheckable(true);
    group->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);

    auto* outer = new QVBoxLayout(group);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* content = new QWidget(group);
    outer->addWidget(content);

    outForm = new QFormLayout(content);
    outForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    outForm->setContentsMargins(0, 4, 0, 0);
    outForm->setSpacing(6);

    auto syncCollapsed = [group, content](bool on) {
        content->setVisible(on);
        group->setProperty("collapsed", !on);
        if (group->style())
        {
            group->style()->unpolish(group);
            group->style()->polish(group);
        }
        group->updateGeometry();
    };
    QObject::connect(group, &QGroupBox::toggled, content, syncCollapsed);
    group->setChecked(startExpanded);
    syncCollapsed(startExpanded);
    return group;
}

inline int populateGeologyCombo(QComboBox* combo, const QString& selfUuid)
{
    if (!combo)
        return 0;
    const QString currentUuid = combo->currentData().toString();
    const QSignalBlocker blocker(combo);
    combo->clear();

    auto* doc = GeomManager::CadDocument::getInstance();
    if (!doc)
        return 0;

    const auto map = doc->getShapMap();
    int defaultIdx = -1;
    for (auto it = map.cbegin(); it != map.cend(); ++it)
    {
        if (it.key() == selfUuid)
            continue;
        CadBody* b = it.value();
        if (!b || !b->getShape() || b->getShape()->IsNull())
            continue;
        combo->addItem(b->getName().isEmpty() ? it.key() : b->getName(), it.key());
        if (b->getName().contains(QStringLiteral("地形")) ||
            b->getName().contains(QStringLiteral("地质")) ||
            !b->faceGroups().isEmpty())
        {
            defaultIdx = combo->count() - 1;
        }
    }

    if (!currentUuid.isEmpty())
    {
        const int idx = combo->findData(currentUuid);
        if (idx >= 0)
            combo->setCurrentIndex(idx);
    }
    else if (defaultIdx >= 0)
    {
        combo->setCurrentIndex(defaultIdx);
    }
    return combo->count();
}

inline void drawDimH(QPainter& painter, double x1, double x2, double y, const QString& label)
{
    if (std::abs(x2 - x1) < 12.0)
        return;
    painter.save();
    painter.setPen(QPen(QColor(71, 85, 105), 0.9));
    painter.drawLine(QPointF(x1, y), QPointF(x2, y));
    painter.drawLine(QPointF(x1, y - 3.0), QPointF(x1, y + 3.0));
    painter.drawLine(QPointF(x2, y - 3.0), QPointF(x2, y + 3.0));

    QFont f = painter.font();
    f.setPointSize(7);
    painter.setFont(f);
    const QFontMetricsF fm(f);
    const QRectF textBox = fm.boundingRect(label).adjusted(-3.0, -1.0, 3.0, 1.0);
    const double cx = 0.5 * (x1 + x2);
    QRectF pill(cx - 0.5 * textBox.width(), y - 0.5 * textBox.height(), textBox.width(), textBox.height());
    painter.fillRect(pill, QColor(248, 250, 252, 230));
    painter.setPen(QColor(30, 64, 175));
    painter.drawText(pill, Qt::AlignCenter, label);
    painter.restore();
}

inline void drawDimV(QPainter& painter, double x, double y1, double y2, const QString& label)
{
    if (std::abs(y2 - y1) < 12.0)
        return;
    painter.save();
    painter.setPen(QPen(QColor(71, 85, 105), 0.9));
    painter.drawLine(QPointF(x, y1), QPointF(x, y2));
    painter.drawLine(QPointF(x - 3.0, y1), QPointF(x + 3.0, y1));
    painter.drawLine(QPointF(x - 3.0, y2), QPointF(x + 3.0, y2));

    QFont f = painter.font();
    f.setPointSize(7);
    painter.setFont(f);
    const QFontMetricsF fm(f);
    const QRectF textBox = fm.boundingRect(label).adjusted(-3.0, -1.0, 3.0, 1.0);
    const double cy = 0.5 * (y1 + y2);
    QRectF pill(x + 3.0, cy - 0.5 * textBox.height(), textBox.width(), textBox.height());
    painter.fillRect(pill, QColor(248, 250, 252, 230));
    painter.setPen(QColor(30, 64, 175));
    painter.drawText(pill, Qt::AlignCenter, label);
    painter.restore();
}

} // namespace TemplateDialogHelpers

#endif
