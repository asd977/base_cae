#pragma once
#ifndef SEEPAGETEMPLATEDIALOG_H
#define SEEPAGETEMPLATEDIALOG_H

#include "BasePage.h"
#include "../builders/TemplateGeometryBuilder.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>

class QResizeEvent;
class QShowEvent;

class SeepageTemplateDialog : public BasePage
{
    Q_OBJECT
  public:
    explicit SeepageTemplateDialog(QWidget* parent = nullptr);
    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;
    void beforeLoad() override {}
    void beforeUnload() override {}
    void applyPreset(int presetIndex);

  protected:
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

  private slots:
    void onGenerateClicked();
    void updateConditionalFields();

  private:
    SeepageTemplateParams collectParams() const;
    void syncAutoDerivedFields();
    void updateDiagram();

    QComboBox* m_typeCombo = nullptr;
    QFormLayout* m_mainForm = nullptr;
    QLineEdit* m_lengthEdit = nullptr;
    QLineEdit* m_depthEdit = nullptr;
    QLineEdit* m_thicknessEdit = nullptr;
    QLineEdit* m_cutoffDepthEdit = nullptr;
    QLineEdit* m_pitWidthEdit = nullptr;
    QLineEdit* m_pitDepthEdit = nullptr;
    QLineEdit* m_drainHoleCountEdit = nullptr;
    QCheckBox* m_enableTwoLayer = nullptr;
    QCheckBox* m_enableDrainBlanket = nullptr;

    QGroupBox* m_advancedGroup = nullptr;
    QFormLayout* m_advancedForm = nullptr;
    QCheckBox* m_autoFitCheck = nullptr;
    QLineEdit* m_upperLayerDepthEdit = nullptr;
    QLineEdit* m_cutoffThicknessEdit = nullptr;
    QLineEdit* m_cutoffPosRatioEdit = nullptr;
    QLineEdit* m_drainLengthEdit = nullptr;
    QLineEdit* m_drainThicknessEdit = nullptr;
    QLineEdit* m_drainHoleRadiusEdit = nullptr;
    QLineEdit* m_drainHoleDepthEdit = nullptr;

    QLabel* diagramLabel = nullptr;
    QPixmap diagramPixmap;
};

#endif
