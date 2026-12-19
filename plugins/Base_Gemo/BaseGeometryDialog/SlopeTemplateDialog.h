#pragma once
#ifndef SLOPETEMPLATEDIALOG_H
#define SLOPETEMPLATEDIALOG_H

#include "BasePage.h"
#include "../builders/TemplateGeometryBuilder.h"

#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPixmap>

class SlopeTemplateDialog : public BasePage
{
    Q_OBJECT
  public:
    explicit SlopeTemplateDialog(QWidget* parent = nullptr);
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
    SlopeTemplateParams collectParams() const;
    void syncAutoDerivedFields();
    void updateDiagram();
    void refreshGeologyCombo();
    void applyTargetGeologyDefaults();

    QFormLayout* m_mainForm = nullptr;
    QLineEdit* hEdit = nullptr;
    QLineEdit* slopeRatioEdit = nullptr;
    QLineEdit* benchCountEdit = nullptr;
    QLineEdit* lenEdit = nullptr;
    QCheckBox* m_enableOverburden = nullptr;
    QLineEdit* m_overburdenDepthEdit = nullptr;
    QCheckBox* m_enableWeakLayer = nullptr;
    QLineEdit* m_weakDipAngleEdit = nullptr;

    QGroupBox* m_advancedGroup = nullptr;
    QFormLayout* m_advancedForm = nullptr;
    QCheckBox* m_autoFitCheck = nullptr;
    QLineEdit* topPlatformEdit = nullptr;
    QLineEdit* benchWidthEdit = nullptr;
    QLineEdit* toeExtensionEdit = nullptr;
    QLineEdit* baseHeightEdit = nullptr;
    QLineEdit* m_weakThicknessEdit = nullptr;
    QLineEdit* m_weakToeElevEdit = nullptr;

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
