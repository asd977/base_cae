#pragma once

#include <PickManager.h>
#include <ServiceRegistry.h>
#include <StyleManager.h>
#include <services/PhySicalFieldService.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleValidator>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QSet>
#include <QSignalBlocker>
#include <QString>
#include <QStyle>
#include <QVector>
#include <QWidget>

#include <vtkDataArray.h>
#include <vtkPointData.h>
#include <vtkUnstructuredGrid.h>

#include <algorithm>
#include <cmath>

namespace PhysicalFieldUi
{

inline QDoubleValidator* installLoadNumericValidator(QLineEdit* edit,
                                                     const QString& placeholder = QStringLiteral("0"))
{
    if (!edit)
        return nullptr;

    auto* validator = new QDoubleValidator(edit);
    validator->setNotation(QDoubleValidator::ScientificNotation);
    QLocale cLocale = QLocale::c();
    cLocale.setNumberOptions(QLocale::RejectGroupSeparator);
    validator->setLocale(cLocale);
    edit->setValidator(validator);
    if (edit->placeholderText().isEmpty() && !placeholder.isEmpty())
        edit->setPlaceholderText(placeholder);

    QObject::connect(edit, &QLineEdit::textChanged, edit,
                     [edit](const QString& text)
                     {
                         const QString trimmed = text.trimmed();
                         if (trimmed.isEmpty())
                         {
                             StyleManager::setStatusTone(edit, QString());
                             edit->setToolTip(QString());
                             return;
                         }
                         bool ok = false;
                         const double val = QLocale::c().toDouble(trimmed, &ok);
                         const bool valid = ok && std::isfinite(val);
                         StyleManager::setStatusTone(
                             edit,
                             valid ? QString() : QStringLiteral("error"));
                         edit->setToolTip(
                             valid ? QString()
                                   : QStringLiteral("请输入有效数值（支持科学计数法，如 1e5）。"));
                     });
    return validator;
}

inline double parseLoadLineEdit(const QLineEdit* edit, bool* okOut = nullptr)
{
    if (!edit)
    {
        if (okOut)
            *okOut = true;
        return 0.0;
    }
    const QString trimmed = edit->text().trimmed();
    if (trimmed.isEmpty())
    {
        if (okOut)
            *okOut = true;
        return 0.0;
    }
    bool ok = false;
    const double value = QLocale::c().toDouble(trimmed, &ok);
    const bool valid = ok && std::isfinite(value);
    if (okOut)
        *okOut = valid;
    return valid ? value : 0.0;
}

inline QString resolveOwnerPageTitle(const QString& prevUuid)
{
    const QString trimmed = prevUuid.trimmed();
    if (trimmed.isEmpty() || trimmed == QLatin1String("-1"))
        return QStringLiteral("无");
    if (auto* svc = ServiceRegistry::instance().getService<PhysicalFieldService>())
    {
        const QString title = svc->pageTitleByUuid(trimmed).trimmed();
        if (!title.isEmpty())
            return title;
    }
    return QStringLiteral("其他荷载项");
}

inline QVector<vtkIdType> mapSolidPointIdsToLinePointIds(vtkUnstructuredGrid* solidGrid,
                                                         vtkUnstructuredGrid* lineGrid,
                                                         const QVector<vtkIdType>& solidPointIds)
{
    if (!solidGrid || !lineGrid || solidPointIds.isEmpty())
        return {};

    vtkDataArray* solidNodeIds =
        solidGrid->GetPointData() ? solidGrid->GetPointData()->GetArray("node_id") : nullptr;
    if (!solidNodeIds && solidGrid->GetPointData())
        solidNodeIds = solidGrid->GetPointData()->GetArray("NodeId");

    vtkDataArray* lineNodeIds =
        lineGrid->GetPointData() ? lineGrid->GetPointData()->GetArray("node_id") : nullptr;
    if (!lineNodeIds && lineGrid->GetPointData())
        lineNodeIds = lineGrid->GetPointData()->GetArray("NodeId");

    if (!solidNodeIds || !lineNodeIds)
        return {};

    QHash<int, vtkIdType> linePidByNodeId;
    const vtkIdType lineCount =
        std::min(lineGrid->GetNumberOfPoints(), lineNodeIds->GetNumberOfTuples());
    linePidByNodeId.reserve(int(lineCount * 1.3));
    for (vtkIdType lp = 0; lp < lineCount; ++lp)
        linePidByNodeId.insert(int(std::llround(lineNodeIds->GetTuple1(lp))), lp);

    QSet<vtkIdType> mapped;
    const vtkIdType solidCount =
        std::min(solidGrid->GetNumberOfPoints(), solidNodeIds->GetNumberOfTuples());
    for (vtkIdType sp : solidPointIds)
    {
        if (sp < 0 || sp >= solidCount)
            continue;
        const int nid = int(std::llround(solidNodeIds->GetTuple1(sp)));
        auto it = linePidByNodeId.constFind(nid);
        if (it != linePidByNodeId.constEnd())
            mapped.insert(it.value());
    }

    QVector<vtkIdType> out = mapped.values().toVector();
    std::sort(out.begin(), out.end());
    return out;
}

inline void updateGroupControlsAvailability(
    QComboBox* combo, QPushButton* addButton,
    const QString& availableTip = QStringLiteral("选择边界分组后点击“添加”"),
    const QString& emptyTip = QStringLiteral("当前维度没有可用边界分组"))
{
    if (!combo)
        return;
    const bool available = combo->count() > 0;
    combo->setEnabled(available);
    combo->setToolTip(available ? availableTip : emptyTip);
    if (addButton)
    {
        addButton->setEnabled(available);
        addButton->setToolTip(available ? availableTip : emptyTip);
    }
}

inline void syncPickCheckboxWithEsc(QObject* receiver, QCheckBox* checkBox,
                                    const QString& domain, const QString& uuid)
{
    if (!receiver || !checkBox)
        return;
    QObject::connect(
        &PickManager::instance(), &PickManager::clickPickEnabledChanged, receiver,
        [checkBox, domain, uuid](const QString& changedDomain, const QString& changedUuid,
                                 bool enabled)
        {
            if (changedDomain != domain || changedUuid != uuid)
                return;
            if (checkBox->isChecked() != enabled)
            {
                const QSignalBlocker blocker(checkBox);
                checkBox->setChecked(enabled);
            }
        });
}

class BoundarySelectionBar final : public QWidget
{
  public:
    explicit BoundarySelectionBar(QWidget* parent = nullptr) : QWidget(parent)
    {
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(8);

        m_summaryLabel = new QLabel(QStringLiteral("已选择 0 项"), this);
        m_summaryLabel->setWordWrap(true);
        m_summaryLabel->setProperty("secondary", true);

        m_clearButton = new QPushButton(QStringLiteral("清空选区"), this);
        m_clearButton->setEnabled(false);
        m_clearButton->setToolTip(QStringLiteral("清空当前页面在三维视图中的全部已选对象。"));

        layout->addWidget(m_summaryLabel, 1);
        layout->addWidget(m_clearButton, 0, Qt::AlignRight | Qt::AlignVCenter);
    }

    QLabel* summaryLabel() const { return m_summaryLabel; }
    QPushButton* clearButton() const { return m_clearButton; }

    void updateCount(int count, const QString& unitText, const QString& zeroText = QString())
    {
        if (m_summaryLabel)
        {
            if (count > 0)
            {
                m_summaryLabel->setText(QStringLiteral("已选择 %1 %2").arg(count).arg(unitText));
                m_summaryLabel->setProperty("secondary", false);
            }
            else
            {
                QString noun = unitText;
                if (noun.startsWith(QStringLiteral("个")) || noun.startsWith(QStringLiteral("条")))
                    noun = noun.mid(1);
                m_summaryLabel->setText(zeroText.isEmpty()
                                            ? QStringLiteral("尚未选择%1").arg(noun)
                                            : zeroText);
                m_summaryLabel->setProperty("secondary", true);
            }
            m_summaryLabel->style()->unpolish(m_summaryLabel);
            m_summaryLabel->style()->polish(m_summaryLabel);
        }
        if (m_clearButton)
            m_clearButton->setEnabled(count > 0);
    }

  private:
    QLabel* m_summaryLabel = nullptr;
    QPushButton* m_clearButton = nullptr;
};

} // namespace PhysicalFieldUi
