#pragma once

#include <QSet>
#include <QStringList>
#include <QVector>
#include <QWidget>

class QLabel;
class QToolButton;
class QFrame;

namespace QtCharts
{
class QChart;
}
class QChart;

class CurvePlotWidget : public QWidget
{
    Q_OBJECT

  public:
    explicit CurvePlotWidget(QWidget* parent = nullptr);
    ~CurvePlotWidget() override;

    bool loadDataFromTraceFile(const QString& filePath, const QString& xField,
                               const QSet<QString>& yFields, QString* errMsg = nullptr);
    void applyTheme(const QString& themeName);
    void setHighlightRow(int rowIndex);
    bool exportImage(QWidget* parent = nullptr);
    bool exportCsv(QWidget* parent = nullptr);
    bool hasData() const { return !m_points.isEmpty(); }

  protected:
    void changeEvent(QEvent* event) override;

  private slots:
    void resetChartView();
    void setNormalized(bool normalized);
    void setLegendVisible(bool visible);

  private:
    struct TracePoint
    {
        double istep = 0.0;
        double fos = 0.0;
        double ptot = 0.0;
        double maxUr = 0.0;
        double loop = 0.0;

        bool hasIstep = false;
        bool hasFos = false;
        bool hasPtot = false;
        bool hasMaxUr = false;
        bool hasLoop = false;
    };

    class InteractiveChartView;

    bool parseTraceLine(const QString& line, TracePoint& point) const;
    void renderPlot();
    void updateSummary();
    void applyChartTheme();
    QStringList normalizedFieldOrder(const QSet<QString>& fields) const;
    double fieldValue(const TracePoint& point, const QString& field, bool* valid = nullptr) const;
    QString fieldDisplayName(const QString& field) const;
    void updateStatus(const QString& text, bool error = false);

  private:
    QFrame* m_toolbar = nullptr;
    QLabel* m_titleLabel = nullptr;
    QLabel* m_summaryLabel = nullptr;
    QLabel* m_statusLabel = nullptr;
    QToolButton* m_legendButton = nullptr;
    QToolButton* m_normalizeButton = nullptr;
    QToolButton* m_fitButton = nullptr;
    QToolButton* m_exportImageButton = nullptr;
    QToolButton* m_exportCsvButton = nullptr;

    QChart* m_chart = nullptr;
    InteractiveChartView* m_chartView = nullptr;

    QString m_themeName;
    QString m_tracePath;
    QString m_xField = QStringLiteral("ISTEP");
    QStringList m_yFields;
    QVector<TracePoint> m_points;
    bool m_normalized = false;
    bool m_showLegend = false;
    bool m_dualAxisActive = false;
    int m_highlightedRow = -1;
};
