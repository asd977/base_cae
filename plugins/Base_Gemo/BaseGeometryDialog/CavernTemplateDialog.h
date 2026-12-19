#pragma once
#ifndef CAVERNTEMPLATEDIALOG_H
#define CAVERNTEMPLATEDIALOG_H

#include "BasePage.h"
#include "../builders/TemplateGeometryBuilder.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>

class CavernTemplateDialog : public BasePage
{
    Q_OBJECT
  public:
    explicit CavernTemplateDialog(QWidget* parent = nullptr);
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;
    void beforeLoad() override {}
    void beforeUnload() override {}
    void applyPreset(int presetIndex);

  private slots:
    void onPreviewClicked();
    void onGenerateClicked();
    void onLinkGeologyToggled(bool checked);
    void updateConditionalFields();

  private:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    CavernTemplateParams collectParams() const;
    void syncAutoDerivedFields();
    void updateDiagram();
    void refreshGeologyCombo();
    void applyTargetGeologyDefaults();

    QComboBox* m_sectionCombo = nullptr;
    QComboBox* m_layoutCombo = nullptr;

    QFormLayout* m_mainForm = nullptr;
    QLineEdit* spanEdit = nullptr;
    QLineEdit* wallHEdit = nullptr;
    QLineEdit* archHEdit = nullptr;
    QLineEdit* lenEdit = nullptr;
    QLineEdit* stageEdit = nullptr;
    QLineEdit* pillarWidthEdit = nullptr;
    QLineEdit* branchSpanEdit = nullptr;
    QLineEdit* branchLengthEdit = nullptr;

    QGroupBox* m_advancedGroup = nullptr;
    QFormLayout* m_advancedForm = nullptr;
    QCheckBox* m_autoFitCheck = nullptr;
    QLineEdit* sideRockEdit = nullptr;
    QLineEdit* topRockEdit = nullptr;
    QLineEdit* bottomRockEdit = nullptr;
    QLineEdit* craneBenchWEdit = nullptr;
    QLineEdit* craneBenchHEdit = nullptr;
    QLineEdit* auxScaleEdit = nullptr;
    QLineEdit* branchHeightEdit = nullptr;

    QGroupBox* m_geoGroup = nullptr;
    QFormLayout* m_geoForm = nullptr;
    QComboBox* m_geologyCombo = nullptr;
    QLineEdit* m_posXEdit = nullptr;
    QLineEdit* m_posYEdit = nullptr;
    QLineEdit* m_posZEdit = nullptr;

    QLabel* diagramLabel = nullptr;
    QPixmap diagramPixmap;
};

#endif
