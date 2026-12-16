#pragma once

#include <BasePage.h>

class QGroupBox;
class QTableWidget;
class VisualWidgetService;

namespace Ui
{
class CurveSettingsWidget;
}

class CurveSettingsWidget : public BasePage
{
    Q_OBJECT
  public:
    explicit CurveSettingsWidget(VisualWidgetService* visualService, QWidget* parent = nullptr);
    ~CurveSettingsWidget() override;

    void beforeLoad() override;
    void beforeUnload() override;

    QJsonObject saveJson() override;
    void loadJson(const QJsonObject& obj) override;

    bool exportCurveCsv(QWidget* parent = nullptr) const;

  private slots:
    void reloadAndShowCurve();
    void onResultDirChanged();

  private:
    void initResultDirectoryOptions();
    void refreshFilesForCurrentDir();
    void applyDefaultAxesForTrace(const QString& traceFilePath);
    void populateTrialTable(const QString& traceFilePath);
    QString selectedResultDirectoryPath() const;
    QString selectedTraceFilePath() const;
    QStringList selectedYFields() const;
    void updateLoopAvailability();
    void setStatus(const QString& text, bool error = false);

  private:
    Ui::CurveSettingsWidget* ui = nullptr;
    VisualWidgetService* m_visualService = nullptr;
    QGroupBox* m_tableGroup = nullptr;
    QTableWidget* m_trialTable = nullptr;
    bool m_initialized = false;
    bool m_loadingState = false;
    bool m_userCustomizedAxes = false;
    QString m_lastAutoAxisTraceFile;
};
