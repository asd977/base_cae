#include "StyleManager.h"
#include "ThemedIcon.h"

#include <QApplication>
#include <QColor>
#include <QDebug>
#include <QFile>
#include <QGroupBox>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPixmap>
#include <QProxyStyle>
#include <QStyle>
#include <QStyleOption>
#include <QWidget>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace
{
class NeutralCheckStyle final : public QProxyStyle
{
  public:
    NeutralCheckStyle() : QProxyStyle(nullptr) {}

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                       const QWidget* widget = nullptr) const override
    {
        if (!option || !painter)
        {
            QProxyStyle::drawPrimitive(element, option, painter, widget);
            return;
        }

        const bool isCheck =
            element == PE_IndicatorCheckBox || element == PE_IndicatorItemViewItemCheck;
        const bool isRadio = element == PE_IndicatorRadioButton;
        if (!isCheck && !isRadio)
        {
            QProxyStyle::drawPrimitive(element, option, painter, widget);
            return;
        }

        const bool enabled = option->state.testFlag(State_Enabled);
        const bool hovered = option->state.testFlag(State_MouseOver);
        const bool pressed = option->state.testFlag(State_Sunken);
        const bool checked = option->state.testFlag(State_On);
        const bool partial = option->state.testFlag(State_NoChange);

        const QString theme =
            qApp ? qApp->property("uiTheme").toString().trimmed().toLower() : QString();

        QColor borderColor;
        QColor fillColor;
        QColor markColor;
        if (theme == QStringLiteral("dark"))
        {
            borderColor = !enabled   ? QColor(QStringLiteral("#4b535c"))
                          : hovered ? QColor(QStringLiteral("#8ca3b8"))
                                    : QColor(QStringLiteral("#647280"));
            fillColor = !enabled   ? QColor(QStringLiteral("#252a30"))
                        : pressed ? QColor(QStringLiteral("#353d45"))
                                  : QColor(QStringLiteral("#1f252b"));
            markColor = enabled ? QColor(QStringLiteral("#66a9e6"))
                                : QColor(QStringLiteral("#8e9ca8"));
        }
        else if (theme == QStringLiteral("blue"))
        {
            borderColor = !enabled   ? QColor(QStringLiteral("#afc4d6"))
                          : hovered ? QColor(QStringLiteral("#2f74c0"))
                                    : QColor(QStringLiteral("#6c95be"));
            fillColor = !enabled   ? QColor(QStringLiteral("#e8f1f9"))
                        : pressed ? QColor(QStringLiteral("#d2e5f7"))
                                  : QColor(QStringLiteral("#ffffff"));
            markColor = enabled ? QColor(QStringLiteral("#1b62b3"))
                                : QColor(QStringLiteral("#95aac0"));
        }
        else
        {
            borderColor = !enabled   ? QColor(QStringLiteral("#c8cfd6"))
                          : hovered ? QColor(QStringLiteral("#4a6b82"))
                                    : QColor(QStringLiteral("#8a96a3"));
            fillColor = !enabled   ? QColor(QStringLiteral("#f2f4f6"))
                        : pressed ? QColor(QStringLiteral("#e6ecf1"))
                                  : QColor(QStringLiteral("#ffffff"));
            markColor = enabled ? QColor(QStringLiteral("#285f89"))
                                : QColor(QStringLiteral("#9aa3ac"));
        }

        const int preferredSide = isRadio ? 15 : 16;
        const int side = qMin(preferredSide, qMin(option->rect.width(), option->rect.height()));
        QRect indicatorRect(0, 0, side, side);
        indicatorRect.moveCenter(option->rect.center());
        const QRectF outerRect = QRectF(indicatorRect).adjusted(0.65, 0.65, -0.65, -0.65);

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setPen(QPen(borderColor, 1.15));
        painter->setBrush(fillColor);

        if (isRadio)
        {
            painter->drawEllipse(outerRect);
            if (checked)
            {
                const qreal dotSide = qMax<qreal>(5.5, side * 0.44);
                QRectF dotRect(0.0, 0.0, dotSide, dotSide);
                dotRect.moveCenter(outerRect.center());
                painter->setPen(Qt::NoPen);
                painter->setBrush(markColor);
                painter->drawEllipse(dotRect);
            }
        }
        else
        {
            painter->drawRoundedRect(outerRect, 3.0, 3.0);
            if (checked)
            {
                const qreal x = indicatorRect.left();
                const qreal y = indicatorRect.top();
                QPainterPath checkPath;
                checkPath.moveTo(x + side * 0.22, y + side * 0.52);
                checkPath.lineTo(x + side * 0.43, y + side * 0.72);
                checkPath.lineTo(x + side * 0.79, y + side * 0.30);
                painter->setPen(
                    QPen(markColor, 1.75, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                painter->setBrush(Qt::NoBrush);
                painter->drawPath(checkPath);
            }
            else if (partial)
            {
                painter->setPen(QPen(markColor, 1.8, Qt::SolidLine, Qt::RoundCap));
                painter->drawLine(QPointF(indicatorRect.left() + side * 0.25,
                                          indicatorRect.top() + side * 0.50),
                                  QPointF(indicatorRect.left() + side * 0.75,
                                          indicatorRect.top() + side * 0.50));
            }
        }

        painter->restore();
    }

    int pixelMetric(PixelMetric metric, const QStyleOption* option = nullptr,
                    const QWidget* widget = nullptr) const override
    {
        if (metric == PM_IndicatorWidth || metric == PM_IndicatorHeight)
        {
            if (qobject_cast<const QGroupBox*>(widget))
                return 14;
            return 16;
        }
        if (metric == PM_ExclusiveIndicatorWidth || metric == PM_ExclusiveIndicatorHeight)
            return 15;
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

void setPaletteColors(QPalette& palette, const QColor& window, const QColor& windowText,
                      const QColor& base, const QColor& alternateBase,
                      const QColor& button, const QColor& borderLight,
                      const QColor& borderMid, const QColor& borderDark,
                      const QColor& highlight, const QColor& highlightedText,
                      const QColor& disabledText, const QColor& placeholder,
                      const QColor& toolTipBase, const QColor& toolTipText)
{
    palette.setColor(QPalette::Window, window);
    palette.setColor(QPalette::WindowText, windowText);
    palette.setColor(QPalette::Base, base);
    palette.setColor(QPalette::AlternateBase, alternateBase);
    palette.setColor(QPalette::ToolTipBase, toolTipBase);
    palette.setColor(QPalette::ToolTipText, toolTipText);
    palette.setColor(QPalette::Text, windowText);
    palette.setColor(QPalette::Button, button);
    palette.setColor(QPalette::ButtonText, windowText);
    palette.setColor(QPalette::BrightText, highlightedText);
    palette.setColor(QPalette::Highlight, highlight);
    palette.setColor(QPalette::HighlightedText, highlightedText);
    palette.setColor(QPalette::PlaceholderText, placeholder);
    palette.setColor(QPalette::Light, borderLight);
    palette.setColor(QPalette::Midlight, borderLight);
    palette.setColor(QPalette::Mid, borderMid);
    palette.setColor(QPalette::Dark, borderDark);
    palette.setColor(QPalette::Shadow, borderDark.darker(125));
    palette.setColor(QPalette::Link, highlight);
    palette.setColor(QPalette::LinkVisited, highlight.darker(115));

    palette.setColor(QPalette::Disabled, QPalette::WindowText, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::Text, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::PlaceholderText, disabledText);
    palette.setColor(QPalette::Disabled, QPalette::Highlight, borderMid);
    palette.setColor(QPalette::Disabled, QPalette::HighlightedText, disabledText);
}

QPalette paletteForTheme(const QString& themeName, const QStyle* style)
{
    QPalette palette = style ? style->standardPalette() : QPalette();

    if (themeName == QStringLiteral("dark"))
    {
        setPaletteColors(palette,
                         QColor(QStringLiteral("#1d2329")),
                         QColor(QStringLiteral("#e7edf2")),
                         QColor(QStringLiteral("#242b32")),
                         QColor(QStringLiteral("#2a323a")),
                         QColor(QStringLiteral("#293139")),
                         QColor(QStringLiteral("#4d5964")),
                         QColor(QStringLiteral("#3d4852")),
                         QColor(QStringLiteral("#20262c")),
                         QColor(QStringLiteral("#3b6f96")),
                         QColor(QStringLiteral("#ffffff")),
                         QColor(QStringLiteral("#78838d")),
                         QColor(QStringLiteral("#909ba5")),
                         QColor(QStringLiteral("#2d353d")),
                         QColor(QStringLiteral("#f2f5f7")));
    }
    else if (themeName == QStringLiteral("blue"))
    {
        setPaletteColors(palette,
                         QColor("#9ec2e8"), QColor("#103259"), QColor("#ffffff"),
                         QColor("#eef5fc"), QColor("#d2e4f7"), QColor("#f6faff"),
                         QColor("#7ca5d1"), QColor("#367dc9"), QColor("#1e6bc0"),
                         QColor("#ffffff"), QColor("#7c98b5"), QColor("#5b81ab"),
                         QColor("#144275"), QColor("#ffffff"));
    }
    else
    {
        setPaletteColors(palette,
                         QColor(QStringLiteral("#eef1f5")),
                         QColor(QStringLiteral("#1d2733")),
                         QColor(QStringLiteral("#ffffff")),
                         QColor(QStringLiteral("#f6f8fa")),
                         QColor(QStringLiteral("#ffffff")),
                         QColor(QStringLiteral("#ffffff")),
                         QColor(QStringLiteral("#d2dae2")),
                         QColor(QStringLiteral("#99a6b2")),
                         QColor(QStringLiteral("#2a638f")),
                         QColor(QStringLiteral("#ffffff")),
                         QColor(QStringLiteral("#8994a0")),
                         QColor(QStringLiteral("#8d98a4")),
                         QColor(QStringLiteral("#ffffff")),
                         QColor(QStringLiteral("#1d2733")));
    }

    return palette;
}
} // namespace

bool StyleManager::applyStyleSheet(QApplication& app, const QString& resourcePath)
{
    QFile styleFile(resourcePath);
    if (!styleFile.open(QFile::ReadOnly | QFile::Text))
    {
        qWarning() << "Unable to open style sheet" << resourcePath << styleFile.errorString();
        return false;
    }

    const QString styleSheet = QString::fromUtf8(styleFile.readAll());
    app.setStyleSheet(styleSheet);
    return true;
}

QString StyleManager::normalizeThemeName(const QString& themeName)
{
    const QString value = themeName.trimmed().toLower();
    if (value == QStringLiteral("dark") || value == QStringLiteral("blue"))
        return value;
    return QStringLiteral("light");
}

QString StyleManager::themeResourcePath(const QString& themeName)
{
    const QString normalized = normalizeThemeName(themeName);
    if (normalized == QStringLiteral("dark"))
        return QStringLiteral(":/resources/style/app_dark.qss");
    if (normalized == QStringLiteral("blue"))
        return QStringLiteral(":/resources/style/app_blue.qss");
    return QStringLiteral(":/resources/style/app.qss");
}

QString StyleManager::currentThemeName()
{
    auto* app = qobject_cast<QApplication*>(QApplication::instance());
    return app ? normalizeThemeName(app->property("uiTheme").toString())
               : QStringLiteral("light");
}

QString StyleManager::themeDisplayName(const QString& themeName)
{
    const QString normalized = normalizeThemeName(themeName);
    if (normalized == QStringLiteral("dark"))
        return QStringLiteral("暗色");
    if (normalized == QStringLiteral("blue"))
        return QStringLiteral("深蓝");
    return QStringLiteral("浅灰");
}

QFont StyleManager::defaultUiFont()
{
    QFont font;
    font.setFamilies({QStringLiteral("Microsoft YaHei UI"), QStringLiteral("Microsoft YaHei"),
                      QStringLiteral("Segoe UI")});
    font.setPointSizeF(10.0);
    font.setWeight(QFont::Normal);
    font.setStyleStrategy(static_cast<QFont::StyleStrategy>(
        QFont::PreferAntialias | QFont::PreferQuality));
    font.setHintingPreference(QFont::PreferDefaultHinting);
    return font;
}

QFont StyleManager::monospaceFont()
{
    QFont font;
    font.setFamilies({QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                      QStringLiteral("Microsoft YaHei UI")});
    font.setPointSizeF(9.5);
    font.setWeight(QFont::Normal);
    font.setStyleStrategy(QFont::PreferAntialias);
    return font;
}

QIcon StyleManager::appIcon()
{
    // Prefer built-in PNG resources so the PowerChina emblem loads reliably
    // even if external imageformats/qico.dll is unavailable.
    QImage source(QStringLiteral(":/resources/powerchina.png"));
    if (source.isNull())
        source.load(QStringLiteral(":/branding/powerchina.png"));
    if (!source.isNull())
    {
        QIcon icon;
        constexpr int kSizes[] = {16, 20, 24, 32, 40, 48, 64, 128, 256};
        for (int s : kSizes)
        {
            const int pad = (s >= 24) ? qMax(1, qRound(s * 0.04)) : ((s >= 20) ? 1 : 0);
            const int avail = s - 2 * pad;
            const QImage scaled = source.scaled(avail, avail, Qt::KeepAspectRatio,
                                                Qt::SmoothTransformation);
            QImage canvas(s, s, QImage::Format_ARGB32_Premultiplied);
            canvas.fill(Qt::transparent);
            QPainter painter(&canvas);
            painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
            painter.drawImage((s - scaled.width()) / 2, (s - scaled.height()) / 2, scaled);
            painter.end();
            icon.addPixmap(QPixmap::fromImage(canvas));
        }
        if (!icon.isNull())
            return icon;
    }
    return QIcon(QStringLiteral(":/resources/icon.ico"));
}

void StyleManager::applyNativeWindowIcon(QWidget* window)
{
    if (!window)
        return;

    const QIcon icon = appIcon();
    if (!icon.isNull())
        window->setWindowIcon(icon);

#ifdef Q_OS_WIN
    if (!window->isWindow())
        return;
    const WId wid = window->winId();
    if (!wid)
        return;
    HWND hwnd = reinterpret_cast<HWND>(wid);

    // Resolve DPI-accurate Windows taskbar / titlebar icon dimensions.
    int bigW = GetSystemMetrics(SM_CXICON);
    int bigH = GetSystemMetrics(SM_CYICON);
    int smallW = GetSystemMetrics(SM_CXSMICON);
    int smallH = GetSystemMetrics(SM_CYSMICON);

    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    using GetSystemMetricsForDpiFn = int(WINAPI*)(int, UINT);
    if (HMODULE user32 = GetModuleHandleW(L"user32.dll"))
    {
        auto getDpi = reinterpret_cast<GetDpiForWindowFn>(
            GetProcAddress(user32, "GetDpiForWindow"));
        auto getMetricsDpi = reinterpret_cast<GetSystemMetricsForDpiFn>(
            GetProcAddress(user32, "GetSystemMetricsForDpi"));
        if (getDpi && getMetricsDpi)
        {
            const UINT dpi = getDpi(hwnd);
            if (dpi > 0)
            {
                bigW = getMetricsDpi(SM_CXICON, dpi);
                bigH = getMetricsDpi(SM_CYICON, dpi);
                smallW = getMetricsDpi(SM_CXSMICON, dpi);
                smallH = getMetricsDpi(SM_CYSMICON, dpi);
            }
        }
    }

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    HICON hBig = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, bigW, bigH, LR_DEFAULTCOLOR | LR_SHARED));
    HICON hSmall = static_cast<HICON>(LoadImageW(
        hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, smallW, smallH, LR_DEFAULTCOLOR | LR_SHARED));

    if (hBig)
    {
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(hBig));
        SetClassLongPtrW(hwnd, GCLP_HICON, reinterpret_cast<LONG_PTR>(hBig));
    }
    if (hSmall)
    {
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(hSmall));
        SetClassLongPtrW(hwnd, GCLP_HICONSM, reinterpret_cast<LONG_PTR>(hSmall));
    }
#endif
}

void StyleManager::ensureCheckStyle(QApplication& app)
{
    if (!app.property("_geoCaeNeutralCheckStyle").toBool())
    {
        app.setProperty("_geoCaeNeutralCheckStyle", true);
        app.setStyle(new NeutralCheckStyle);
    }
}

void StyleManager::setStatusTone(QWidget* widget, const QString& tone)
{
    if (!widget)
        return;
    if (widget->property("statusTone").toString() == tone && widget->styleSheet().isEmpty())
        return;
    if (!widget->styleSheet().isEmpty())
        widget->setStyleSheet(QString());
    widget->setProperty("statusTone", tone);
    if (QStyle* s = widget->style())
    {
        s->unpolish(widget);
        s->polish(widget);
    }
    widget->update();
}

bool StyleManager::applyTheme(QApplication& app, const QString& themeName)
{
    const QString normalized = normalizeThemeName(themeName);
    app.setProperty("uiTheme", normalized);
    ensureCheckStyle(app);
    app.setFont(defaultUiFont());
    ThemedIcon::clearCache();
    app.setPalette(paletteForTheme(normalized, app.style()));
    return applyStyleSheet(app, themeResourcePath(normalized));
}
