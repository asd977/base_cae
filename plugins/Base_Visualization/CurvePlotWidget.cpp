#include "CurvePlotWidget.h"

#include <StyleManager.h>

#include <QAbstractAxis>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHash>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QStyle>
#include <QTextStream>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <QtCharts/QChart>
#include <QtCharts/QChartView>
#include <QtCharts/QLegend>
#include <QtCharts/QLegendMarker>
#include <QtCharts/QLineSeries>
#include <QtCharts/QScatterSeries>
#include <QtCharts/QValueAxis>

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
struct CurveThemePalette
{
    QColor canvasBg;
    QColor plotBg;
    QColor toolbarBg;
    QColor border;
    QColor grid;
    QColor axisLine;
    QColor textPrimary;
    QColor textSecondary;
    QColor crosshair;
    QColor tooltipBg;
    QColor tooltipBorder;
    QColor markerCenter;
};

CurveThemePalette paletteForTheme(const QString& themeName)
{
    const QString theme = StyleManager::normalizeThemeName(themeName);
    if (theme == QStringLiteral("dark"))
    {
        return {
            QColor(QStringLiteral("#1f262d")),
            QColor(QStringLiteral("#252d35")),
            QColor(QStringLiteral("#232b33")),
            QColor(QStringLiteral("#3a4550")),
            QColor(QStringLiteral("#323c46")),
            QColor(QStringLiteral("#647485")),
            QColor(QStringLiteral("#e2eaf2")),
            QColor(QStringLiteral("#a7b7c7")),
            QColor(QStringLiteral("#7890a8")),
            QColor(34, 42, 50, 238),
            QColor(QStringLiteral("#4f6172")),
            QColor(QStringLiteral("#252d35")),
        };
    }
    if (theme == QStringLiteral("blue"))
    {
        return {
            QColor(QStringLiteral("#f5f9fc")),
            QColor(QStringLiteral("#ffffff")),
            QColor(QStringLiteral("#eaf2f9")),
            QColor(QStringLiteral("#c7d8e8")),
            QColor(QStringLiteral("#e4edf5")),
            QColor(QStringLiteral("#8ca3b8")),
            QColor(QStringLiteral("#1b2a3a")),
            QColor(QStringLiteral("#4c6175")),
            QColor(QStringLiteral("#5c7fa3")),
            QColor(255, 255, 255, 242),
            QColor(QStringLiteral("#b4c9dc")),
            QColor(QStringLiteral("#ffffff")),
        };
    }
    return {
        QColor(QStringLiteral("#f7f9fb")),
        QColor(QStringLiteral("#ffffff")),
        QColor(QStringLiteral("#f1f4f7")),
        QColor(QStringLiteral("#d5dde5")),
        QColor(QStringLiteral("#e8edf2")),
        QColor(QStringLiteral("#94a3b8")),
        QColor(QStringLiteral("#1f2937")),
        QColor(QStringLiteral("#52606d")),
        QColor(QStringLiteral("#64748b")),
        QColor(255, 255, 255, 244),
        QColor(QStringLiteral("#cbd5e1")),
        QColor(QStringLiteral("#ffffff")),
    };
}

const QStringList& supportedFields()
{
    static const QStringList fields = {
        QStringLiteral("FOS"),
        QStringLiteral("PTOT"),
        QStringLiteral("MAX UR"),
        QStringLiteral("LOOP"),
    };
    return fields;
}

QColor seriesColor(const QString& field)
{
    const QString key = field.trimmed().toUpper();
    if (key == QStringLiteral("FOS"))
        return QColor(31, 119, 180);
    if (key == QStringLiteral("PTOT"))
        return QColor(217, 119, 6);
    if (key == QStringLiteral("MAX UR") || key == QStringLiteral("MAXUR"))
        return QColor(22, 163, 74);
    if (key == QStringLiteral("LOOP"))
        return QColor(204, 51, 51);
    return QColor(90, 100, 110);
}

QString canonicalFieldName(QString field)
{
    field = field.trimmed().toUpper();
    field.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral(" "));
    if (field == QStringLiteral("SRF"))
        return QStringLiteral("FOS");
    if (field == QStringLiteral("MAXUR") || field == QStringLiteral("MAX_UR") ||
        field == QStringLiteral("MAXVAL_UR"))
        return QStringLiteral("MAX UR");
    return field;
}

bool parseTraceHeader(const QString& line, QHash<QString, int>& columnIndices, int& headerTokenCount)
{
    if (line.contains(QLatin1Char('=')))
        return false;

    const QStringList tokens =
        line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tokens.size() < 2)
        return false;

    QHash<QString, int> detected;
    for (int i = 0; i < tokens.size(); ++i)
    {
        const QString canonical = canonicalFieldName(tokens.at(i));
        if (canonical == QStringLiteral("ISTEP") || canonical == QStringLiteral("FOS") ||
            canonical == QStringLiteral("PTOT") || canonical == QStringLiteral("MAX UR") ||
            canonical == QStringLiteral("LOOP"))
        {
            detected.insert(canonical, i);
        }
    }

    if (detected.size() < 2)
        return false;

    columnIndices = detected;
    headerTokenCount = tokens.size();
    return true;
}

bool parseTraceTableRow(const QString& line, const QHash<QString, int>& columnIndices,
                        int headerTokenCount, QVector<double>& parsedValues,
                        QStringList& parsedFields)
{
    if (columnIndices.isEmpty() || line.contains(QLatin1Char('=')))
        return false;

    const QStringList tokens =
        line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    if (tokens.size() < 2)
        return false;

    parsedValues.clear();
    parsedFields.clear();
    for (auto it = columnIndices.constBegin(); it != columnIndices.constEnd(); ++it)
    {
        int col = it.value();
        if (it.key() == QStringLiteral("MAX UR") && headerTokenCount > 0 &&
            tokens.size() > headerTokenCount)
            col = tokens.size() - 1;
        if (col < 0 || col >= tokens.size())
            return false;

        bool ok = false;
        const double value = tokens.at(col).toDouble(&ok);
        if (!ok)
            return false;

        parsedFields.push_back(it.key());
        parsedValues.push_back(value);
    }

    return !parsedFields.isEmpty();
}

QFont chartUiFont(int pointSize, bool bold = false)
{
    QFont font(QStringLiteral("Microsoft YaHei UI"), pointSize);
    font.setBold(bold);
    return font;
}

QString formatAxisLabelPattern(double lo, double hi, const QString& field, bool normalized)
{
    if (normalized)
        return QStringLiteral("%.2f");
    const QString key = canonicalFieldName(field);
    const double span = std::abs(hi - lo);
    const double mag = std::max(std::abs(lo), std::abs(hi));

    if (key == QStringLiteral("ISTEP") || key == QStringLiteral("LOOP"))
        return span >= 4.0 ? QStringLiteral("%.0f") : QStringLiteral("%.1f");

    if (mag > 0.0 && (mag < 1.0e-3 || mag >= 1.0e5))
        return QStringLiteral("%.2e");

    if (span <= 0.0)
        return QStringLiteral("%.3g");

    const double step = span / 5.0;
    int decimals = 0;
    if (step > 0.0 && std::isfinite(step))
        decimals = std::max(0, static_cast<int>(std::ceil(-std::log10(step))) + 1);
    decimals = qBound(0, decimals, 5);
    return QStringLiteral("%.%1f").arg(decimals);
}

QString formatTooltipNumber(double value, const QString& field)
{
    if (!std::isfinite(value))
        return QStringLiteral("—");
    const QString key = canonicalFieldName(field);
    if (key == QStringLiteral("ISTEP") || key == QStringLiteral("LOOP"))
        return QString::number(value, 'f', std::abs(value - std::round(value)) < 1e-6 ? 0 : 1);
    if (key == QStringLiteral("FOS"))
        return QString::number(value, 'f', 3);
    const double absV = std::abs(value);
    if (absV > 0.0 && (absV < 1.0e-3 || absV >= 1.0e5))
        return QString::number(value, 'e', 3);
    return QString::number(value, 'g', 6);
}

void computePaddedRange(double minV, double maxV, double& outMin, double& outMax,
                        double padFraction = 0.07)
{
    if (!std::isfinite(minV) || !std::isfinite(maxV))
    {
        outMin = 0.0;
        outMax = 1.0;
        return;
    }
    if (maxV < minV)
        std::swap(minV, maxV);
    const double span = maxV - minV;
    if (span <= 1.0e-12)
    {
        const double delta = std::max(std::abs(minV) * 0.05, 1.0e-4);
        outMin = minV - delta;
        outMax = maxV + delta;
        return;
    }
    const double pad = span * padFraction;
    outMin = minV - pad;
    outMax = maxV + pad;
}

bool needsDualYAxis(double min0, double max0, double min1, double max1)
{
    const double span0 = std::max(max0 - min0, 1.0e-12);
    const double span1 = std::max(max1 - min1, 1.0e-12);
    const double mag0 = std::max({std::abs(min0), std::abs(max0), span0});
    const double mag1 = std::max({std::abs(min1), std::abs(max1), span1});
    const double spanRatio = std::max(span0, span1) / std::min(span0, span1);
    const double magRatio = std::max(mag0, mag1) / std::min(mag0, mag1);
    return spanRatio >= 5.0 || magRatio >= 5.0;
}

void configureValueAxis(QValueAxis* axis, const QString& title, double minV, double maxV,
                        const QString& labelFormat, const CurveThemePalette& pal,
                        const QColor& titleColorOverride = QColor(), bool tightBounds = false)
{
    if (!axis)
        return;
    axis->setTitleText(title);
    axis->setTitleFont(chartUiFont(9, true));
    axis->setLabelsFont(chartUiFont(9, false));
    axis->setLinePen(QPen(pal.axisLine, 1.0));
    axis->setGridLinePen(QPen(pal.grid, 1.0, Qt::SolidLine));
    axis->setLabelsColor(pal.textSecondary);
    axis->setTitleBrush(QBrush(titleColorOverride.isValid() ? titleColorOverride : pal.textPrimary));

    const double rawSpan = maxV - minV;
    if (tightBounds && std::isfinite(rawSpan) && rawSpan > 1.0e-12)
    {
        // Choose a clean engineering step (1, 2, 2.5, 5 * 10^k) giving 5-7 ticks without over-expanding.
        const double targetStep = rawSpan / 5.0;
        const double decade = std::pow(10.0, std::floor(std::log10(targetStep)));
        const double norm = targetStep / decade;
        double mult = 1.0;
        if (norm <= 1.0) mult = 1.0;
        else if (norm <= 2.0) mult = 2.0;
        else if (norm <= 2.5) mult = 2.5;
        else if (norm <= 5.0) mult = 5.0;
        else mult = 10.0;
        const double step = mult * decade;
        const double niceMin = std::floor(minV / step + 1.0e-9) * step;
        const double niceMax = std::ceil(maxV / step - 1.0e-9) * step;
        const int ticks = qBound(2, static_cast<int>(std::llround((niceMax - niceMin) / step)) + 1, 9);
        axis->setLabelFormat(labelFormat);
        axis->setRange(niceMin, niceMax);
        axis->setTickCount(ticks);
        return;
    }

    axis->setLabelFormat(labelFormat);
    axis->setTickCount(6);
    axis->setRange(minV, maxV);
    axis->applyNiceNumbers();
}

struct HoverSeriesSnapshot
{
    QString fieldKey;
    QString displayName;
    QColor color;
    QAbstractSeries* series = nullptr;
    QVector<int> sourceRows;
    QVector<QPointF> plotPoints;
    QVector<double> rawValues;
};
} // namespace

class CurvePlotWidget::InteractiveChartView final : public QChartView
{
  public:
    explicit InteractiveChartView(QChart* chart, QWidget* parent = nullptr)
        : QChartView(chart, parent)
    {
        setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        setMouseTracking(true);
        setRubberBand(QChartView::NoRubberBand);
        setFrameShape(QFrame::NoFrame);
        setBackgroundRole(QPalette::NoRole);
    }

    void setSnapshotData(const QString& xFieldKey, const QString& xDisplayName,
                         const QVector<HoverSeriesSnapshot>& seriesList,
                         const CurveThemePalette& palette, bool normalized)
    {
        m_xFieldKey = xFieldKey;
        m_xDisplayName = xDisplayName;
        m_series = seriesList;
        m_palette = palette;
        m_normalized = normalized;
        m_hoverActive = false;
        m_hoverSourceRow = -1;
        viewport()->update();
    }

    void setThemePalette(const CurveThemePalette& palette)
    {
        m_palette = palette;
        viewport()->update();
    }

    void setSelectedSourceRow(int row)
    {
        m_selectedSourceRow = row;
        viewport()->update();
    }

    void setResetCallback(std::function<void()> cb) { m_onReset = std::move(cb); }

  protected:
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (m_panning)
        {
            const QPointF delta = event->position() - m_lastPanPos;
            m_lastPanPos = event->position();
            if (chart())
                chart()->scroll(-delta.x(), delta.y());
            viewport()->update();
            event->accept();
            return;
        }

        updateHoverAt(event->position());
        QChartView::mouseMoveEvent(event);
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if ((event->button() == Qt::MiddleButton || event->button() == Qt::LeftButton) &&
            chart() && chart()->plotArea().contains(event->position()))
        {
            m_panning = true;
            m_lastPanPos = event->position();
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        QChartView::mousePressEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (m_panning && (event->button() == Qt::MiddleButton || event->button() == Qt::LeftButton))
        {
            m_panning = false;
            unsetCursor();
            updateHoverAt(event->position());
            event->accept();
            return;
        }
        QChartView::mouseReleaseEvent(event);
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && m_onReset)
        {
            m_onReset();
            event->accept();
            return;
        }
        QChartView::mouseDoubleClickEvent(event);
    }

    void wheelEvent(QWheelEvent* event) override
    {
        if (chart() && chart()->plotArea().contains(event->position()))
        {
            const qreal factor = event->angleDelta().y() > 0 ? 1.15 : (1.0 / 1.15);
            chart()->zoom(factor);
            updateHoverAt(event->position());
            event->accept();
            return;
        }
        QChartView::wheelEvent(event);
    }

    void leaveEvent(QEvent* event) override
    {
        m_hoverActive = false;
        m_hoverSourceRow = -1;
        viewport()->update();
        QChartView::leaveEvent(event);
    }

    void drawForeground(QPainter* painter, const QRectF& rect) override
    {
        QChartView::drawForeground(painter, rect);
        if (!chart() || m_series.isEmpty())
            return;

        const QRectF plotRect = chart()->plotArea();
        if (!plotRect.isValid() || plotRect.width() < 20.0 || plotRect.height() < 20.0)
            return;

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);

        const int targetRow = m_hoverActive ? m_hoverSourceRow : m_selectedSourceRow;
        if (targetRow >= 0)
        {
            QVector<QPair<int, QPointF>> screenPts;
            double xCoord = std::numeric_limits<double>::quiet_NaN();
            double xRaw = std::numeric_limits<double>::quiet_NaN();

            for (int s = 0; s < m_series.size(); ++s)
            {
                const auto& snap = m_series.at(s);
                if (!snap.series)
                    continue;
                const int idx = snap.sourceRows.indexOf(targetRow);
                if (idx < 0 || idx >= snap.plotPoints.size())
                    continue;
                const QPointF pt = snap.plotPoints.at(idx);
                const QPointF mapped = chart()->mapToPosition(pt, snap.series);
                if (!std::isfinite(xCoord))
                {
                    xCoord = mapped.x();
                    xRaw = pt.x();
                }
                screenPts.push_back({s, mapped});
            }

            if (std::isfinite(xCoord) && xCoord >= plotRect.left() - 2.0 &&
                xCoord <= plotRect.right() + 2.0)
            {
                // Vertical crosshair hairline
                QPen linePen(m_palette.crosshair, 1.0, Qt::DashLine);
                painter->setPen(linePen);
                painter->drawLine(QPointF(xCoord, plotRect.top()),
                                  QPointF(xCoord, plotRect.bottom()));

                // Highlight rings on each active series
                for (const auto& entry : screenPts)
                {
                    const QPointF& p = entry.second;
                    if (!plotRect.adjusted(-4, -4, 4, 4).contains(p))
                        continue;
                    const QColor& c = m_series.at(entry.first).color;
                    painter->setPen(QPen(c, 2.2));
                    painter->setBrush(m_palette.markerCenter);
                    painter->drawEllipse(p, 5.0, 5.0);
                }

                // Clean engineering readout box
                drawTooltipBox(painter, plotRect, xCoord, xRaw, screenPts, targetRow);
            }
        }

        painter->restore();
    }

  private:
    void updateHoverAt(const QPointF& viewPos)
    {
        if (!chart() || m_series.isEmpty())
        {
            if (m_hoverActive)
            {
                m_hoverActive = false;
                m_hoverSourceRow = -1;
                viewport()->update();
            }
            return;
        }

        const QRectF plotRect = chart()->plotArea();
        if (!plotRect.contains(viewPos))
        {
            if (m_hoverActive)
            {
                m_hoverActive = false;
                m_hoverSourceRow = -1;
                viewport()->update();
            }
            return;
        }

        int bestRow = -1;
        qreal bestDist = std::numeric_limits<qreal>::max();
        for (const auto& snap : m_series)
        {
            if (!snap.series)
                continue;
            for (int i = 0; i < snap.plotPoints.size(); ++i)
            {
                const QPointF sp = chart()->mapToPosition(snap.plotPoints.at(i), snap.series);
                const qreal dx = std::abs(sp.x() - viewPos.x());
                if (dx < bestDist)
                {
                    bestDist = dx;
                    bestRow = snap.sourceRows.at(i);
                }
            }
        }

        const bool active = bestRow >= 0 && bestDist <= 36.0;
        if (active != m_hoverActive || bestRow != m_hoverSourceRow)
        {
            m_hoverActive = active;
            m_hoverSourceRow = active ? bestRow : -1;
            viewport()->update();
        }
    }

    void drawTooltipBox(QPainter* painter, const QRectF& plotRect, double xCoord, double xRaw,
                        const QVector<QPair<int, QPointF>>& screenPts, int targetRow)
    {
        const QFont headerFont = chartUiFont(8, true);
        const QFont rowFont = chartUiFont(8, false);
        const QFontMetrics headerFm(headerFont);
        const QFontMetrics rowFm(rowFont);

        const QString headerText =
            QStringLiteral("%1：%2")
                .arg(m_xDisplayName, formatTooltipNumber(xRaw, m_xFieldKey));

        struct LineItem
        {
            QColor color;
            QString text;
        };
        QVector<LineItem> lines;
        int maxTextW = headerFm.horizontalAdvance(headerText);

        for (const auto& entry : screenPts)
        {
            const auto& snap = m_series.at(entry.first);
            const int idx = snap.sourceRows.indexOf(targetRow);
            if (idx < 0 || idx >= snap.rawValues.size())
                continue;
            const QString line = QStringLiteral("%1：%2")
                                     .arg(snap.displayName,
                                          formatTooltipNumber(snap.rawValues.at(idx), snap.fieldKey));
            lines.push_back({snap.color, line});
            maxTextW = std::max(maxTextW, rowFm.horizontalAdvance(line) + 14);
        }

        const int padX = 10;
        const int padY = 7;
        const int lineGap = 4;
        const int boxW = maxTextW + padX * 2;
        const int boxH = padY * 2 + headerFm.height() +
                         (lines.isEmpty() ? 0 : 4 + lines.size() * rowFm.height() +
                                                    (lines.size() - 1) * lineGap);

        double boxX = xCoord + 14.0;
        if (boxX + boxW > plotRect.right() - 6.0)
            boxX = xCoord - 14.0 - boxW;
        boxX = std::max(plotRect.left() + 6.0, boxX);

        double anchorY = plotRect.top() + 10.0;
        if (!screenPts.isEmpty())
        {
            double minY = plotRect.bottom();
            for (const auto& entry : screenPts)
                minY = std::min(minY, entry.second.y());
            anchorY = qBound(plotRect.top() + 8.0, minY - boxH * 0.5,
                             plotRect.bottom() - boxH - 8.0);
        }

        const QRectF boxRect(boxX, anchorY, boxW, boxH);
        QPainterPath path;
        path.addRoundedRect(boxRect, 4.0, 4.0);
        painter->setPen(QPen(m_palette.tooltipBorder, 1.0));
        painter->setBrush(m_palette.tooltipBg);
        painter->drawPath(path);

        double curY = boxRect.top() + padY + headerFm.ascent();
        painter->setFont(headerFont);
        painter->setPen(m_palette.textPrimary);
        painter->drawText(QPointF(boxRect.left() + padX, curY), headerText);

        curY += headerFm.descent() + 4.0;
        painter->setFont(rowFont);
        for (const auto& item : lines)
        {
            const double dotCenterY = curY + rowFm.height() * 0.5;
            painter->setPen(Qt::NoPen);
            painter->setBrush(item.color);
            painter->drawEllipse(QPointF(boxRect.left() + padX + 4.0, dotCenterY), 3.2, 3.2);

            painter->setPen(m_palette.textSecondary);
            painter->drawText(QPointF(boxRect.left() + padX + 13.0, curY + rowFm.ascent()),
                              item.text);
            curY += rowFm.height() + lineGap;
        }
    }

  private:
    QString m_xFieldKey;
    QString m_xDisplayName;
    QVector<HoverSeriesSnapshot> m_series;
    CurveThemePalette m_palette;
    bool m_normalized = false;
    bool m_hoverActive = false;
    int m_hoverSourceRow = -1;
    int m_selectedSourceRow = -1;
    bool m_panning = false;
    QPointF m_lastPanPos;
    std::function<void()> m_onReset;
};

CurvePlotWidget::CurvePlotWidget(QWidget* parent) : QWidget(parent)
{
    setAttribute(Qt::WA_StyledBackground, true);
    setObjectName(QStringLiteral("curvePlotRoot"));

    auto* rootLayout = new QVBoxLayout(this);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    m_toolbar = new QFrame(this);
    m_toolbar->setObjectName(QStringLiteral("curvePlotToolbar"));
    m_toolbar->setAttribute(Qt::WA_StyledBackground, true);

    auto* toolbarLayout = new QHBoxLayout(m_toolbar);
    toolbarLayout->setContentsMargins(10, 5, 10, 5);
    toolbarLayout->setSpacing(4);

    m_titleLabel = new QLabel(tr("计算过程曲线"), m_toolbar);
    m_titleLabel->setObjectName(QStringLiteral("curvePlotTitleLabel"));
    m_titleLabel->setFont(chartUiFont(10, true));
    m_titleLabel->setMinimumWidth(0);
    m_titleLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    toolbarLayout->addWidget(m_titleLabel, 1);

    auto makeButton = [this](const QString& text, const QString& tooltip)
    {
        auto* button = new QToolButton(m_toolbar);
        button->setObjectName(QStringLiteral("curvePlotToolButton"));
        button->setText(text);
        button->setToolTip(tooltip);
        button->setAutoRaise(true);
        button->setMinimumHeight(24);
        button->setCursor(Qt::PointingHandCursor);
        return button;
    };

    m_legendButton = makeButton(tr("图例"), tr("显示或隐藏图表图例"));
    m_legendButton->setCheckable(true);
    connect(m_legendButton, &QToolButton::toggled, this, &CurvePlotWidget::setLegendVisible);
    toolbarLayout->addWidget(m_legendButton);

    m_normalizeButton =
        makeButton(tr("趋势对比"), tr("将各曲线按自身范围映射到 0–1，便于多指标比较变化趋势"));
    m_normalizeButton->setCheckable(true);
    connect(m_normalizeButton, &QToolButton::toggled, this, &CurvePlotWidget::setNormalized);
    toolbarLayout->addWidget(m_normalizeButton);

    m_fitButton = makeButton(tr("适应视图"), tr("恢复完整曲线范围（双击图表也可复位）"));
    connect(m_fitButton, &QToolButton::clicked, this, &CurvePlotWidget::resetChartView);
    toolbarLayout->addWidget(m_fitButton);

    m_exportImageButton = makeButton(tr("导出图片"), tr("导出高清白底曲线图 (PNG)"));
    connect(m_exportImageButton, &QToolButton::clicked, this, [this]() { exportImage(this); });
    toolbarLayout->addWidget(m_exportImageButton);

    m_exportCsvButton = makeButton(tr("导出 CSV"), tr("导出当前曲线数据为 CSV 表格"));
    connect(m_exportCsvButton, &QToolButton::clicked, this, [this]() { exportCsv(this); });
    toolbarLayout->addWidget(m_exportCsvButton);

    rootLayout->addWidget(m_toolbar);

    m_summaryLabel = new QLabel(this);
    m_summaryLabel->setObjectName(QStringLiteral("curvePlotSummaryLabel"));
    m_summaryLabel->setContentsMargins(12, 4, 12, 4);
    m_summaryLabel->setWordWrap(true);
    m_summaryLabel->setVisible(false);
    rootLayout->addWidget(m_summaryLabel);

    m_chart = new QChart();
    m_chart->setAnimationOptions(QChart::NoAnimation);
    m_chart->setMargins(QMargins(12, 10, 14, 10));
    m_chart->setBackgroundRoundness(0.0);
    m_chart->legend()->setVisible(false);
    m_chart->legend()->setAlignment(Qt::AlignTop);
    m_chart->legend()->setFont(chartUiFont(9, false));
    m_chart->legend()->setMarkerShape(QLegend::MarkerShapeFromSeries);

    m_chartView = new InteractiveChartView(m_chart, this);
    m_chartView->setObjectName(QStringLiteral("curvePlotChartView"));
    m_chartView->setResetCallback([this]() { resetChartView(); });
    rootLayout->addWidget(m_chartView, 1);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setObjectName(QStringLiteral("curvePlotStatusLabel"));
    m_statusLabel->setContentsMargins(12, 4, 12, 6);
    rootLayout->addWidget(m_statusLabel);

    applyTheme(StyleManager::currentThemeName());
    updateStatus(tr("请选择可用的计算过程结果。"));
}

CurvePlotWidget::~CurvePlotWidget() = default;

void CurvePlotWidget::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    if (event && (event->type() == QEvent::StyleChange ||
                  event->type() == QEvent::PaletteChange ||
                  event->type() == QEvent::ApplicationPaletteChange))
    {
        const QString current = StyleManager::currentThemeName();
        if (current != m_themeName)
            applyTheme(current);
    }
}

void CurvePlotWidget::applyTheme(const QString& themeName)
{
    m_themeName = StyleManager::normalizeThemeName(themeName);
    applyChartTheme();
    if (!m_points.isEmpty() && !m_yFields.isEmpty())
        renderPlot();
}

void CurvePlotWidget::applyChartTheme()
{
    const CurveThemePalette pal = paletteForTheme(m_themeName);

    setStyleSheet(QStringLiteral(
                      "QWidget#curvePlotRoot { background: %1; }"
                      "QFrame#curvePlotToolbar { background: %2; border-bottom: 1px solid %3; }"
                      "QLabel#curvePlotTitleLabel { color: %4; background: transparent; }"
                      "QLabel#curvePlotSummaryLabel { color: %5; background: %1; border-bottom: 1px solid %3; }")
                      .arg(pal.canvasBg.name(), pal.toolbarBg.name(), pal.border.name(),
                           pal.textPrimary.name(), pal.textSecondary.name()));

    if (m_chart)
    {
        m_chart->setBackgroundBrush(pal.canvasBg);
        m_chart->setPlotAreaBackgroundVisible(true);
        m_chart->setPlotAreaBackgroundBrush(pal.plotBg);
        m_chart->setPlotAreaBackgroundPen(QPen(pal.border, 1.0));
        if (m_chart->legend())
            m_chart->legend()->setLabelColor(pal.textPrimary);
    }

    if (m_chartView)
    {
        m_chartView->setBackgroundBrush(pal.canvasBg);
        m_chartView->setThemePalette(pal);
    }
}

bool CurvePlotWidget::loadDataFromTraceFile(const QString& filePath, const QString& xField,
                                            const QSet<QString>& yFields, QString* errMsg)
{
    if (m_summaryLabel)
    {
        m_summaryLabel->clear();
        m_summaryLabel->setVisible(false);
    }

    auto clearChart = [this]()
    {
        m_points.clear();
        m_highlightedRow = -1;
        if (m_chart)
        {
            m_chart->removeAllSeries();
            for (QAbstractAxis* ax : m_chart->axes())
                m_chart->removeAxis(ax);
        }
        if (m_chartView)
            m_chartView->setSnapshotData(QString(), QString(), {}, paletteForTheme(m_themeName),
                                         false);
        if (m_exportImageButton)
            m_exportImageButton->setEnabled(false);
        if (m_exportCsvButton)
            m_exportCsvButton->setEnabled(false);
    };

    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        clearChart();
        const QString msg = tr("打开 TRACE 文件失败：%1").arg(QDir::toNativeSeparators(filePath));
        if (errMsg)
            *errMsg = msg;
        updateStatus(msg, true);
        return false;
    }

    QVector<TracePoint> parsed;
    parsed.reserve(1024);
    QHash<QString, int> tableColumns;
    int headerTokenCount = 0;
    QVector<double> rowValues;
    QStringList rowFields;

    while (!file.atEnd())
    {
        const QString line = QString::fromLocal8Bit(file.readLine()).trimmed();
        if (line.isEmpty())
            continue;

        if (parseTraceHeader(line, tableColumns, headerTokenCount))
            continue;

        TracePoint point;
        if (parseTraceLine(line, point))
        {
            parsed.push_back(point);
            continue;
        }

        if (parseTraceTableRow(line, tableColumns, headerTokenCount, rowValues, rowFields))
        {
            for (int i = 0; i < rowFields.size(); ++i)
            {
                const QString& key = rowFields.at(i);
                const double value = rowValues.at(i);
                if (key == QStringLiteral("ISTEP"))
                {
                    point.istep = value;
                    point.hasIstep = true;
                }
                else if (key == QStringLiteral("FOS"))
                {
                    point.fos = value;
                    point.hasFos = true;
                }
                else if (key == QStringLiteral("PTOT"))
                {
                    point.ptot = value;
                    point.hasPtot = true;
                }
                else if (key == QStringLiteral("MAX UR"))
                {
                    point.maxUr = value;
                    point.hasMaxUr = true;
                }
                else if (key == QStringLiteral("LOOP"))
                {
                    point.loop = value;
                    point.hasLoop = true;
                }
            }
            parsed.push_back(point);
        }
    }

    if (parsed.isEmpty())
    {
        clearChart();
        const QString msg = tr("TRACE 文件中没有识别到 ISTEP、FOS、PTOT、MAX UR 或 LOOP 数据。");
        if (errMsg)
            *errMsg = msg;
        updateStatus(msg, true);
        return false;
    }

    const QString canonicalX = canonicalFieldName(xField);
    if (canonicalX != QStringLiteral("ISTEP") && canonicalX != QStringLiteral("LOOP") &&
        canonicalX != QStringLiteral("FOS"))
    {
        const QString msg = tr("不支持的横轴字段：%1").arg(xField);
        if (errMsg)
            *errMsg = msg;
        updateStatus(msg, true);
        return false;
    }

    if (yFields.contains(QStringLiteral("__SHOW_LEGEND__")))
        m_showLegend = true;
    else if (yFields.contains(QStringLiteral("__HIDE_LEGEND__")))
        m_showLegend = false;

    if (m_legendButton)
    {
        const QSignalBlocker b(m_legendButton);
        m_legendButton->setChecked(m_showLegend);
    }

    QStringList orderedFields = normalizedFieldOrder(yFields);
    orderedFields.removeAll(canonicalX);
    if (orderedFields.isEmpty())
    {
        const QString msg = tr("横轴已使用%1，请再选择其他纵轴曲线。")
                                .arg(fieldDisplayName(canonicalX));
        if (errMsg)
            *errMsg = msg;
        updateStatus(msg, true);
        return false;
    }

    bool hasValidPair = false;
    for (const TracePoint& pt : parsed)
    {
        bool xOk = false;
        fieldValue(pt, canonicalX, &xOk);
        if (!xOk)
            continue;
        for (const QString& yf : orderedFields)
        {
            bool yOk = false;
            fieldValue(pt, yf, &yOk);
            if (yOk)
            {
                hasValidPair = true;
                break;
            }
        }
        if (hasValidPair)
            break;
    }
    if (!hasValidPair)
    {
        clearChart();
        const QString msg = tr("TRACE 文件中缺少所选横轴（%1）或纵轴字段的有效数据。")
                                .arg(fieldDisplayName(canonicalX));
        if (errMsg)
            *errMsg = msg;
        updateStatus(msg, true);
        return false;
    }

    m_tracePath = filePath;
    m_xField = canonicalX;
    m_yFields = orderedFields;
    m_points = parsed;
    m_highlightedRow = -1;
    if (m_chartView)
        m_chartView->setSelectedSourceRow(-1);

    if (m_exportImageButton)
        m_exportImageButton->setEnabled(true);
    if (m_exportCsvButton)
        m_exportCsvButton->setEnabled(true);

    renderPlot();
    updateSummary();

    if (errMsg)
        errMsg->clear();
    return true;
}

bool CurvePlotWidget::parseTraceLine(const QString& line, TracePoint& point) const
{
    static const QRegularExpression pairPattern(
        QStringLiteral("(ISTEP|FOS|SRF|PTOT|MAX\\s*UR|MAX_UR|MAXVAL_UR|LOOP)\\s*=\\s*"
                       "([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+)(?:[Ee][+-]?\\d+)?)"),
        QRegularExpression::CaseInsensitiveOption);

    bool foundAny = false;
    QRegularExpressionMatchIterator it = pairPattern.globalMatch(line);
    while (it.hasNext())
    {
        const QRegularExpressionMatch match = it.next();
        const QString key = canonicalFieldName(match.captured(1));
        bool ok = false;
        const double value = match.captured(2).toDouble(&ok);
        if (!ok)
            continue;

        foundAny = true;
        if (key == QStringLiteral("ISTEP"))
        {
            point.istep = value;
            point.hasIstep = true;
        }
        else if (key == QStringLiteral("FOS"))
        {
            point.fos = value;
            point.hasFos = true;
        }
        else if (key == QStringLiteral("PTOT"))
        {
            point.ptot = value;
            point.hasPtot = true;
        }
        else if (key == QStringLiteral("MAX UR"))
        {
            point.maxUr = value;
            point.hasMaxUr = true;
        }
        else if (key == QStringLiteral("LOOP"))
        {
            point.loop = value;
            point.hasLoop = true;
        }
    }

    return foundAny;
}

void CurvePlotWidget::renderPlot()
{
    if (!m_chart || m_points.isEmpty() || m_yFields.isEmpty())
        return;

    const CurveThemePalette pal = paletteForTheme(m_themeName);
    m_chart->zoomReset();
    m_chart->removeAllSeries();
    for (QAbstractAxis* ax : m_chart->axes())
        m_chart->removeAxis(ax);

    struct SeriesData
    {
        QString field;
        QString title;
        QColor color;
        QVector<int> rows;
        QVector<QPointF> points;
        QVector<double> rawY;
        double minY = std::numeric_limits<double>::infinity();
        double maxY = -std::numeric_limits<double>::infinity();
    };

    double minX = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    QVector<SeriesData> prepared;
    prepared.reserve(m_yFields.size());

    for (const QString& field : m_yFields)
    {
        SeriesData sd;
        sd.field = field;
        sd.title = fieldDisplayName(field);
        sd.color = seriesColor(field);

        for (int row = 0; row < m_points.size(); ++row)
        {
            bool xOk = false;
            bool yOk = false;
            const double xv = fieldValue(m_points.at(row), m_xField, &xOk);
            const double yv = fieldValue(m_points.at(row), field, &yOk);
            if (!xOk || !yOk || !std::isfinite(xv) || !std::isfinite(yv))
                continue;
            sd.rows.push_back(row);
            sd.points.push_back(QPointF(xv, yv));
            sd.rawY.push_back(yv);
            minX = std::min(minX, xv);
            maxX = std::max(maxX, xv);
            sd.minY = std::min(sd.minY, yv);
            sd.maxY = std::max(sd.maxY, yv);
        }

        if (!sd.points.isEmpty())
            prepared.push_back(std::move(sd));
    }

    if (prepared.isEmpty() || !std::isfinite(minX) || !std::isfinite(maxX))
    {
        updateStatus(tr("当前选择没有可绘制的有效数值。"), true);
        return;
    }

    if (m_normalized)
    {
        for (SeriesData& sd : prepared)
        {
            const double span = sd.maxY - sd.minY;
            for (QPointF& p : sd.points)
            {
                const double norm =
                    span > std::numeric_limits<double>::epsilon() ? (p.y() - sd.minY) / span : 0.0;
                p.setY(norm);
            }
            sd.minY = 0.0;
            sd.maxY = 1.0;
        }
    }

    m_dualAxisActive = !m_normalized && prepared.size() == 2 &&
                       needsDualYAxis(prepared[0].minY, prepared[0].maxY, prepared[1].minY,
                                      prepared[1].maxY);

    double padMinX = minX, padMaxX = maxX;
    if (maxX - minX <= 1.0e-12)
        computePaddedRange(minX, maxX, padMinX, padMaxX, 0.05);
    auto* xAxis = new QValueAxis(m_chart);
    configureValueAxis(xAxis, fieldDisplayName(m_xField), padMinX, padMaxX,
                       formatAxisLabelPattern(padMinX, padMaxX, m_xField, false), pal, QColor(),
                       true);
    m_chart->addAxis(xAxis, Qt::AlignBottom);

    QValueAxis* leftAxis = new QValueAxis(m_chart);
    QValueAxis* rightAxis = nullptr;

    if (m_dualAxisActive)
    {
        double lo0 = 0.0, hi0 = 1.0;
        double lo1 = 0.0, hi1 = 1.0;
        computePaddedRange(prepared[0].minY, prepared[0].maxY, lo0, hi0);
        computePaddedRange(prepared[1].minY, prepared[1].maxY, lo1, hi1);

        configureValueAxis(leftAxis, prepared[0].title, lo0, hi0,
                           formatAxisLabelPattern(lo0, hi0, prepared[0].field, false), pal,
                           prepared[0].color);
        m_chart->addAxis(leftAxis, Qt::AlignLeft);

        rightAxis = new QValueAxis(m_chart);
        configureValueAxis(rightAxis, prepared[1].title, lo1, hi1,
                           formatAxisLabelPattern(lo1, hi1, prepared[1].field, false), pal,
                           prepared[1].color);
        rightAxis->setGridLineVisible(false);
        m_chart->addAxis(rightAxis, Qt::AlignRight);
    }
    else
    {
        double globalMinY = std::numeric_limits<double>::infinity();
        double globalMaxY = -std::numeric_limits<double>::infinity();
        for (const auto& sd : prepared)
        {
            globalMinY = std::min(globalMinY, sd.minY);
            globalMaxY = std::max(globalMaxY, sd.maxY);
        }
        double lo = 0.0, hi = 1.0;
        if (m_normalized)
        {
            lo = -0.05;
            hi = 1.05;
        }
        else
        {
            computePaddedRange(globalMinY, globalMaxY, lo, hi);
        }
        const QString yTitle =
            m_normalized
                ? tr("相对变化（0–1）")
                : (prepared.size() == 1 ? prepared.first().title : tr("数值（多指标）"));
        const QString fmtField = prepared.size() == 1 ? prepared.first().field : QString();
        configureValueAxis(leftAxis, yTitle, lo, hi,
                           formatAxisLabelPattern(lo, hi, fmtField, m_normalized), pal);
        m_chart->addAxis(leftAxis, Qt::AlignLeft);
    }

    QVector<HoverSeriesSnapshot> snapshots;
    snapshots.reserve(prepared.size());

    for (int i = 0; i < prepared.size(); ++i)
    {
        const SeriesData& sd = prepared.at(i);
        QValueAxis* targetYAxis = (m_dualAxisActive && i == 1 && rightAxis) ? rightAxis : leftAxis;
        const bool singlePoint = sd.points.size() == 1;

        QAbstractSeries* anchorSeries = nullptr;
        if (!singlePoint)
        {
            auto* line = new QLineSeries(m_chart);
            line->setName(sd.title);
            QPen pen(sd.color, 2.2);
            pen.setCapStyle(Qt::RoundCap);
            pen.setJoinStyle(Qt::RoundJoin);
            line->setPen(pen);
            line->replace(sd.points);
            m_chart->addSeries(line);
            line->attachAxis(xAxis);
            line->attachAxis(targetYAxis);
            anchorSeries = line;
        }

        // Draw crisp markers at actual trial points when readable (<= 120 points or single point)
        if (singlePoint || sd.points.size() <= 120)
        {
            auto* scatter = new QScatterSeries(m_chart);
            scatter->setName(singlePoint ? sd.title : QString());
            scatter->setMarkerShape(QScatterSeries::MarkerShapeCircle);
            scatter->setMarkerSize(singlePoint ? 9.0 : (sd.points.size() <= 40 ? 6.5 : 4.5));
            scatter->setColor(pal.markerCenter);
            scatter->setBorderColor(sd.color);
            scatter->replace(sd.points);
            m_chart->addSeries(scatter);
            scatter->attachAxis(xAxis);
            scatter->attachAxis(targetYAxis);
            if (!singlePoint && m_chart->legend())
            {
                for (QLegendMarker* marker : m_chart->legend()->markers(scatter))
                    marker->setVisible(false);
            }
            if (!anchorSeries)
                anchorSeries = scatter;
        }

        HoverSeriesSnapshot snap;
        snap.fieldKey = sd.field;
        snap.displayName = sd.title;
        snap.color = sd.color;
        snap.series = anchorSeries;
        snap.sourceRows = sd.rows;
        snap.plotPoints = sd.points;
        snap.rawValues = sd.rawY;
        snapshots.push_back(std::move(snap));
    }

    const bool autoLegend = prepared.size() > 1;
    if (m_chart->legend())
        m_chart->legend()->setVisible(m_showLegend || autoLegend);
    if (m_legendButton && autoLegend && !m_showLegend)
    {
        // Keep user's explicit toggle state intact while ensuring multi-series remains readable
        m_chart->legend()->setVisible(m_showLegend || m_dualAxisActive);
    }
    if (m_chart->legend())
        m_chart->legend()->setVisible(m_showLegend);

    if (m_titleLabel)
    {
        if (m_xField == QStringLiteral("FOS") && m_yFields.contains(QStringLiteral("LOOP")))
            m_titleLabel->setText(tr("强度折减收敛曲线"));
        else if (m_xField == QStringLiteral("ISTEP") &&
                 m_yFields.contains(QStringLiteral("FOS")))
            m_titleLabel->setText(tr("折减系数试算过程"));
        else
            m_titleLabel->setText(tr("计算过程曲线"));
    }

    if (m_chartView)
    {
        m_chartView->setSnapshotData(m_xField, fieldDisplayName(m_xField), snapshots, pal,
                                     m_normalized);
        m_chartView->setSelectedSourceRow(m_highlightedRow);
    }

    updateStatus(QString());
}

void CurvePlotWidget::updateSummary()
{
    if (!m_summaryLabel)
        return;

    double minFos = std::numeric_limits<double>::max();
    double maxFos = std::numeric_limits<double>::lowest();
    const TracePoint* lastFosPoint = nullptr;
    int fosPointCount = 0;

    for (const TracePoint& point : m_points)
    {
        if (!point.hasFos || !std::isfinite(point.fos))
            continue;

        minFos = std::min(minFos, point.fos);
        maxFos = std::max(maxFos, point.fos);
        lastFosPoint = &point;
        ++fosPointCount;
    }

    if (!lastFosPoint)
    {
        m_summaryLabel->setText(tr("数据点：%1").arg(m_points.size()));
        m_summaryLabel->setVisible(true);
        return;
    }

    const bool hasVaryingFos = fosPointCount >= 2 && (maxFos - minFos) > 1.0e-6;
    const bool isUnitStaticFos = !hasVaryingFos && std::abs(minFos - 1.0) <= 1.0e-6;
    QString summary;
    if (isUnitStaticFos)
    {
        const TracePoint& lastPoint = m_points.back();
        summary = tr("计算步：%1").arg(m_points.size());
        if (lastPoint.hasMaxUr && std::isfinite(lastPoint.maxUr))
            summary += tr(" ｜ 末步最大位移：%1 m")
                           .arg(formatTooltipNumber(lastPoint.maxUr, QStringLiteral("MAX UR")));
        if (lastPoint.hasLoop && std::isfinite(lastPoint.loop))
            summary += tr("（迭代 %1 次）").arg(lastPoint.loop, 0, 'f', 0);
    }
    else
    {
        summary = tr("试算点：%1 ｜ 系数范围：%2–%3 ｜ 末次系数：%4")
                      .arg(fosPointCount)
                      .arg(minFos, 0, 'f', 3)
                      .arg(maxFos, 0, 'f', 3)
                      .arg(lastFosPoint->fos, 0, 'f', 3);
        if (lastFosPoint->hasLoop && std::isfinite(lastFosPoint->loop))
            summary += tr("（迭代 %1 次）").arg(lastFosPoint->loop, 0, 'f', 0);
    }
    if (m_dualAxisActive)
        summary += tr(" ｜ 双纵轴");

    m_summaryLabel->setText(summary);
    m_summaryLabel->setVisible(true);
}

QStringList CurvePlotWidget::normalizedFieldOrder(const QSet<QString>& fields) const
{
    QSet<QString> canonical;
    for (const QString& field : fields)
        canonical.insert(canonicalFieldName(field));

    QStringList ordered;
    for (const QString& field : supportedFields())
    {
        if (canonical.contains(field))
            ordered.push_back(field);
    }
    return ordered;
}

double CurvePlotWidget::fieldValue(const TracePoint& point, const QString& field, bool* valid) const
{
    const QString canonical = canonicalFieldName(field);
    double value = 0.0;
    bool hasValue = false;

    if (canonical == QStringLiteral("ISTEP"))
    {
        value = point.istep;
        hasValue = point.hasIstep;
    }
    else if (canonical == QStringLiteral("FOS"))
    {
        value = point.fos;
        hasValue = point.hasFos;
    }
    else if (canonical == QStringLiteral("PTOT"))
    {
        value = point.ptot;
        hasValue = point.hasPtot;
    }
    else if (canonical == QStringLiteral("MAX UR"))
    {
        value = point.maxUr;
        hasValue = point.hasMaxUr;
    }
    else if (canonical == QStringLiteral("LOOP"))
    {
        value = point.loop;
        hasValue = point.hasLoop;
    }

    if (valid)
        *valid = hasValue;
    return value;
}

QString CurvePlotWidget::fieldDisplayName(const QString& field) const
{
    const QString canonical = canonicalFieldName(field);
    if (canonical == QStringLiteral("FOS"))
        return tr("折减系数");
    if (canonical == QStringLiteral("PTOT"))
        return tr("总荷载");
    if (canonical == QStringLiteral("MAX UR"))
        return tr("最大位移（m）");
    if (canonical == QStringLiteral("LOOP"))
        return tr("迭代次数");
    if (canonical == QStringLiteral("ISTEP"))
        return tr("计算步");
    return field;
}

void CurvePlotWidget::setHighlightRow(int rowIndex)
{
    m_highlightedRow = rowIndex;
    if (m_chartView)
        m_chartView->setSelectedSourceRow(rowIndex);
}

void CurvePlotWidget::resetChartView()
{
    if (!m_chart)
        return;
    renderPlot();
    updateSummary();
}

void CurvePlotWidget::setNormalized(bool normalized)
{
    if (m_normalized == normalized)
        return;
    m_normalized = normalized;
    renderPlot();
    updateSummary();
}

void CurvePlotWidget::setLegendVisible(bool visible)
{
    if (m_showLegend == visible)
        return;
    m_showLegend = visible;
    if (m_chart && m_chart->legend())
        m_chart->legend()->setVisible(m_showLegend);
}

bool CurvePlotWidget::exportImage(QWidget* parent)
{
    if (!m_chartView || m_points.isEmpty())
        return false;

    const QString defaultName =
        QFileInfo(m_tracePath).completeBaseName().isEmpty()
            ? QStringLiteral("curve_plot.png")
            : QFileInfo(m_tracePath).completeBaseName() + QStringLiteral("_curve.png");
    const QString filePath = QFileDialog::getSaveFileName(
        parent ? parent : this, tr("导出曲线图片"), defaultName, tr("PNG 图像 (*.png)"));
    if (filePath.isEmpty())
        return false;

    const QString savedTheme = m_themeName;
    const bool switchedForWhiteBg = (savedTheme == QStringLiteral("dark"));
    if (switchedForWhiteBg)
    {
        m_themeName = QStringLiteral("light");
        applyChartTheme();
        renderPlot();
    }

    const QSize logicalSize = m_chartView->size().expandedTo(QSize(960, 600));
    constexpr int scale = 2;
    QImage image(logicalSize * scale, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::white);
    QPainter painter(&image);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                           QPainter::SmoothPixmapTransform);
    painter.scale(scale, scale);
    m_chartView->render(&painter, QRectF(QPointF(0, 0), QSizeF(logicalSize)),
                        QRect(QPoint(0, 0), m_chartView->size()));
    painter.end();

    if (switchedForWhiteBg)
    {
        m_themeName = savedTheme;
        applyChartTheme();
        renderPlot();
    }

    const bool ok = image.save(filePath, "PNG");
    if (!ok)
        QMessageBox::warning(parent ? parent : this, tr("导出曲线图片"),
                             tr("保存图片失败：%1").arg(filePath));
    return ok;
}

bool CurvePlotWidget::exportCsv(QWidget* parent)
{
    if (m_points.isEmpty())
        return false;

    const QString defaultName =
        QFileInfo(m_tracePath).completeBaseName().isEmpty()
            ? QStringLiteral("curve_data.csv")
            : QFileInfo(m_tracePath).completeBaseName() + QStringLiteral("_curve.csv");
    const QString filePath = QFileDialog::getSaveFileName(
        parent ? parent : this, tr("导出曲线数据"), defaultName, tr("CSV 表格 (*.csv)"));
    if (filePath.isEmpty())
        return false;

    QSaveFile file(filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        QMessageBox::warning(parent ? parent : this, tr("导出曲线数据"),
                             tr("无法写入文件：%1").arg(filePath));
        return false;
    }

    QTextStream out(&file);
    out.setEncoding(QStringConverter::Utf8);
    out << QChar(0xFEFF); // UTF-8 BOM for Excel on Windows

    bool hasStep = false, hasFos = false, hasPtot = false, hasMaxUr = false, hasLoop = false;
    for (const TracePoint& p : m_points)
    {
        hasStep |= p.hasIstep;
        hasFos |= p.hasFos;
        hasPtot |= p.hasPtot;
        hasMaxUr |= p.hasMaxUr;
        hasLoop |= p.hasLoop;
    }

    QStringList headers;
    if (hasStep) headers << QStringLiteral("计算步 (ISTEP)");
    if (hasFos) headers << QStringLiteral("折减系数 (FOS)");
    if (hasPtot) headers << QStringLiteral("总荷载 (PTOT)");
    if (hasMaxUr) headers << QStringLiteral("最大位移 (m)");
    if (hasLoop) headers << QStringLiteral("迭代次数 (LOOP)");
    out << headers.join(QLatin1Char(',')) << QLatin1Char('\n');

    for (const TracePoint& p : m_points)
    {
        QStringList cols;
        if (hasStep) cols << (p.hasIstep ? QString::number(p.istep, 'g', 12) : QString());
        if (hasFos) cols << (p.hasFos ? QString::number(p.fos, 'g', 12) : QString());
        if (hasPtot) cols << (p.hasPtot ? QString::number(p.ptot, 'g', 12) : QString());
        if (hasMaxUr) cols << (p.hasMaxUr ? QString::number(p.maxUr, 'g', 12) : QString());
        if (hasLoop) cols << (p.hasLoop ? QString::number(p.loop, 'g', 12) : QString());
        out << cols.join(QLatin1Char(',')) << QLatin1Char('\n');
    }

    if (!file.commit())
    {
        QMessageBox::warning(parent ? parent : this, tr("导出曲线数据"),
                             tr("保存 CSV 失败：%1").arg(filePath));
        return false;
    }
    return true;
}

void CurvePlotWidget::updateStatus(const QString& text, bool error)
{
    if (!m_statusLabel)
        return;
    m_statusLabel->setVisible(error && !text.trimmed().isEmpty());
    m_statusLabel->setText(error ? text : QString());
    m_statusLabel->setProperty("error", error);
    m_statusLabel->style()->unpolish(m_statusLabel);
    m_statusLabel->style()->polish(m_statusLabel);
}
