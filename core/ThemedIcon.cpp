#include "ThemedIcon.h"
#include "StyleManager.h"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIconEngine>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QPixmapCache>
#include <QRectF>
#include <QSvgRenderer>
#include <QtMath>

namespace
{
QHash<QString, QByteArray>& rawSvgCache()
{
    static QHash<QString, QByteArray> cache;
    return cache;
}

QHash<QString, QImage>& rawRasterCache()
{
    static QHash<QString, QImage> cache;
    return cache;
}

QImage loadRawRaster(const QString& path)
{
    auto& cache = rawRasterCache();
    auto it = cache.constFind(path);
    if (it != cache.constEnd())
        return it.value();

    QImage img(path);
    if (!img.isNull())
        img = img.convertToFormat(QImage::Format_ARGB32);
    cache.insert(path, img);
    return img;
}

QString resolveUnified25DPath(const QString& svgResourcePath)
{
    const QString baseName = QFileInfo(svgResourcePath).completeBaseName();
    if (baseName.isEmpty())
        return QString();

    QString candidate;
    if (svgResourcePath.startsWith(QLatin1String(":/resources/menu/")))
    {
        candidate = QStringLiteral(":/resources/ribbon25d/%1.png").arg(baseName);
    }
    else if (svgResourcePath.startsWith(QLatin1String(":/resources/tree/")))
    {
        candidate = QStringLiteral(":/resources/icons25d/tree/%1.png").arg(baseName);
    }
    else if (svgResourcePath.startsWith(QLatin1String(":/resources/actions/")))
    {
        const QString sketchCandidate =
            QStringLiteral(":/resources/icons25d/sketch/%1.png").arg(baseName);
        if (QFile::exists(sketchCandidate))
            return sketchCandidate;
        candidate = QStringLiteral(":/resources/icons25d/actions/%1.png").arg(baseName);
    }
    return (!candidate.isEmpty() && QFile::exists(candidate)) ? candidate : QString();
}

QImage applyDarkThemeRimAndLift(const QImage& src)
{
    if (src.isNull())
        return src;
    QImage base = src.convertToFormat(QImage::Format_ARGB32);
    const int w = base.width();
    const int h = base.height();

    // Gentle luminance lift so crisp navy edges remain distinct on dark charcoal (#242b32).
    for (int y = 0; y < h; ++y)
    {
        QRgb* line = reinterpret_cast<QRgb*>(base.scanLine(y));
        for (int x = 0; x < w; ++x)
        {
            const int a = qAlpha(line[x]);
            if (a == 0)
                continue;
            const int r = qRed(line[x]);
            const int g = qGreen(line[x]);
            const int b = qBlue(line[x]);
            // Lift dark outlines slightly toward cool steel-blue while keeping bright highlights crisp.
            const int lum = (r * 299 + g * 587 + b * 114) / 1000;
            const int boost = (lum < 90) ? 26 : ((lum < 170) ? 14 : 4);
            line[x] = qRgba(qMin(255, r + boost),
                            qMin(255, g + boost + (lum < 90 ? 6 : 2)),
                            qMin(255, b + boost + (lum < 90 ? 14 : 4)), a);
        }
    }

    // Subtle 1px cool rim glow around the outer silhouette for clean dark-mode separation.
    QImage out(w, h, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QImage halo(w, h, QImage::Format_ARGB32);
    halo.fill(Qt::transparent);
    for (int y = 0; y < h; ++y)
    {
        QRgb* hline = reinterpret_cast<QRgb*>(halo.scanLine(y));
        for (int x = 0; x < w; ++x)
        {
            const int a0 = qAlpha(base.pixel(x, y));
            if (a0 >= 220)
                continue;
            int maxNeighbor = 0;
            for (int dy = -1; dy <= 1; ++dy)
            {
                const int ny = y + dy;
                if (ny < 0 || ny >= h)
                    continue;
                const QRgb* nline = reinterpret_cast<const QRgb*>(base.constScanLine(ny));
                for (int dx = -1; dx <= 1; ++dx)
                {
                    const int nx = x + dx;
                    if (nx < 0 || nx >= w)
                        continue;
                    maxNeighbor = qMax(maxNeighbor, qAlpha(nline[nx]));
                }
            }
            if (maxNeighbor > 64)
            {
                const int ha = qBound(0, (maxNeighbor * 68) / 255, 72);
                hline[x] = qRgba(200, 224, 248, ha);
            }
        }
    }

    QPainter p(&out);
    p.drawImage(0, 0, halo);
    p.drawImage(0, 0, base);
    p.end();
    return out;
}

class ThemedRaster25DIconEngine final : public QIconEngine
{
  public:
    explicit ThemedRaster25DIconEngine(const QString& pngPath)
        : m_path(pngPath), m_valid(!pngPath.isEmpty() && QFile::exists(pngPath))
    {
    }

    QIconEngine* clone() const override
    {
        return new ThemedRaster25DIconEngine(m_path);
    }

    QString key() const override
    {
        return QStringLiteral("ThemedRaster25DIconEngine");
    }

    bool isNull() override
    {
        return !m_valid;
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        return size;
    }

    QList<QSize> availableSizes(QIcon::Mode, QIcon::State) override
    {
        if (!m_valid)
            return {};
        return {QSize(16, 16), QSize(20, 20), QSize(24, 24), QSize(28, 28),
                QSize(32, 32), QSize(48, 48)};
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        Q_UNUSED(state);
        if (!m_valid || size.width() <= 0 || size.height() <= 0)
            return QPixmap();

        const qreal dpr = scale > 0.0 ? scale : 1.0;
        const int physW = qMax(1, size.width());
        const int physH = qMax(1, size.height());
        const QString theme = StyleManager::currentThemeName();
        const QString cacheKey = QStringLiteral("r25d|%1|%2|%3|%4x%5")
                                     .arg(theme, m_path)
                                     .arg(static_cast<int>(mode))
                                     .arg(physW)
                                     .arg(physH);

        QPixmap cached;
        if (QPixmapCache::find(cacheKey, &cached))
        {
            cached.setDevicePixelRatio(dpr);
            return cached;
        }

        const QImage raw = loadRawRaster(m_path);
        if (raw.isNull())
            return QPixmap();

        QImage scaled = raw.scaled(physW, physH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        if (theme == QLatin1String("dark"))
            scaled = applyDarkThemeRimAndLift(scaled);

        QImage canvas(physW, physH, QImage::Format_ARGB32_Premultiplied);
        canvas.fill(Qt::transparent);

        QPainter painter(&canvas);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (mode == QIcon::Disabled)
        {
            // Soft cool-grey desaturation for disabled Ribbon actions.
            QImage grey = scaled.convertToFormat(QImage::Format_ARGB32);
            for (int y = 0; y < grey.height(); ++y)
            {
                QRgb* line = reinterpret_cast<QRgb*>(grey.scanLine(y));
                for (int x = 0; x < grey.width(); ++x)
                {
                    const int a = qAlpha(line[x]);
                    if (a == 0)
                        continue;
                    const int g = qGray(line[x]);
                    line[x] = qRgba(g, g, qMin(255, g + 6), (a * 110) / 255);
                }
            }
            scaled = grey;
        }
        painter.drawImage((physW - scaled.width()) / 2, (physH - scaled.height()) / 2, scaled);
        painter.end();

        QPixmap pm = QPixmap::fromImage(canvas);
        pm.setDevicePixelRatio(dpr);
        QPixmapCache::insert(cacheKey, pm);
        return pm;
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode,
               QIcon::State state) override
    {
        if (!painter || !rect.isValid() || !m_valid)
            return;
        const qreal dpr =
            (painter->device() && painter->device()->devicePixelRatioF() > 0.0)
                ? painter->device()->devicePixelRatioF()
                : 1.0;
        const QSize physSize(qMax(1, qRound(rect.width() * dpr)),
                             qMax(1, qRound(rect.height() * dpr)));
        const QPixmap pm = scaledPixmap(physSize, mode, state, dpr);
        if (pm.isNull())
            return;
        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter->drawPixmap(rect, pm);
        painter->restore();
    }

  private:
    QString m_path;
    bool m_valid = false;
};

QByteArray loadRawSvg(const QString& path)
{
    auto& cache = rawSvgCache();
    auto it = cache.constFind(path);
    if (it != cache.constEnd())
        return it.value();

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QByteArray();

    const QByteArray bytes = file.readAll();
    cache.insert(path, bytes);
    return bytes;
}

void replaceCaseInsensitive(QString& text, const QLatin1String& from, const QLatin1String& to)
{
    text.replace(from, to, Qt::CaseInsensitive);
}

class ThemedSvgIconEngine final : public QIconEngine
{
  public:
    explicit ThemedSvgIconEngine(const QString& path)
        : m_path(path), m_valid(!path.isEmpty() && QFile::exists(path))
    {
    }

    QIconEngine* clone() const override
    {
        return new ThemedSvgIconEngine(m_path);
    }

    QString key() const override
    {
        return QStringLiteral("ThemedSvgIconEngine");
    }

    bool isNull() override
    {
        return !m_valid;
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        return size;
    }

    QList<QSize> availableSizes(QIcon::Mode, QIcon::State) override
    {
        if (!m_valid)
            return {};
        return {QSize(16, 16), QSize(20, 20), QSize(24, 24), QSize(32, 32), QSize(48, 48)};
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State state,
                         qreal scale) override
    {
        Q_UNUSED(state);
        if (!m_valid || size.width() <= 0 || size.height() <= 0)
            return QPixmap();

        // Qt 6 契约：scaledPixmap 的 size 已经是物理像素（logicalSize * scale）
        const qreal dpr = scale > 0.0 ? scale : 1.0;
        const int physW = qMax(1, size.width());
        const int physH = qMax(1, size.height());
        const QString theme = StyleManager::currentThemeName();
        const QString cacheKey = QStringLiteral("ti|%1|%2|%3|%4x%5")
                                     .arg(theme, m_path)
                                     .arg(static_cast<int>(mode))
                                     .arg(physW)
                                     .arg(physH);

        QPixmap cached;
        if (QPixmapCache::find(cacheKey, &cached))
        {
            cached.setDevicePixelRatio(dpr);
            return cached;
        }

        const QByteArray raw = loadRawSvg(m_path);
        if (raw.isEmpty())
            return QPixmap();

        const QByteArray themed = ThemedIcon::resolveThemedSvg(raw, theme);
        QSvgRenderer renderer(themed);
        if (!renderer.isValid())
            return QPixmap();

        QImage image(physW, physH, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (mode == QIcon::Disabled)
            painter.setOpacity(0.40);

        QSizeF defaultSize = renderer.defaultSize();
        QRectF targetRect(0.0, 0.0, static_cast<qreal>(physW), static_cast<qreal>(physH));
        if (defaultSize.isValid() && defaultSize.width() > 0.0 && defaultSize.height() > 0.0)
        {
            const qreal sx = targetRect.width() / defaultSize.width();
            const qreal sy = targetRect.height() / defaultSize.height();
            const qreal s = qMin(sx, sy);
            const qreal rw = defaultSize.width() * s;
            const qreal rh = defaultSize.height() * s;
            targetRect = QRectF((targetRect.width() - rw) * 0.5,
                                (targetRect.height() - rh) * 0.5, rw, rh);
        }

        renderer.render(&painter, targetRect);
        painter.end();

        QPixmap pm = QPixmap::fromImage(image);
        pm.setDevicePixelRatio(dpr);
        QPixmapCache::insert(cacheKey, pm);
        return pm;
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode,
               QIcon::State state) override
    {
        if (!painter || !rect.isValid() || !m_valid)
            return;

        const qreal dpr =
            (painter->device() && painter->device()->devicePixelRatioF() > 0.0)
                ? painter->device()->devicePixelRatioF()
                : 1.0;
        const QSize physSize(qMax(1, qRound(rect.width() * dpr)),
                             qMax(1, qRound(rect.height() * dpr)));
        const QPixmap pm = scaledPixmap(physSize, mode, state, dpr);
        if (pm.isNull())
            return;

        painter->save();
        painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
        painter->drawPixmap(rect, pm);
        painter->restore();
    }

  private:
    QString m_path;
    bool m_valid = false;
};

class SwatchIconEngine final : public QIconEngine
{
  public:
    SwatchIconEngine(const QColor& bg, const QColor& accent, const QColor& border)
        : m_bg(bg), m_accent(accent), m_border(border)
    {
    }

    QIconEngine* clone() const override
    {
        return new SwatchIconEngine(m_bg, m_accent, m_border);
    }

    bool isNull() override
    {
        return false;
    }

    QSize actualSize(const QSize& size, QIcon::Mode, QIcon::State) override
    {
        return size;
    }

    QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State,
                         qreal scale) override
    {
        const qreal dpr = scale > 0.0 ? scale : 1.0;
        const int physW = qMax(1, size.width());
        const int physH = qMax(1, size.height());
        const qreal w = physW / dpr;
        const qreal h = physH / dpr;

        QImage img(physW, physH, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.scale(dpr, dpr);
        if (mode == QIcon::Disabled)
            p.setOpacity(0.45);

        const QRectF r(1.5, 1.5, w - 3.0, h - 3.0);
        p.setPen(QPen(m_border, 1.1));
        p.setBrush(m_bg);
        p.drawRoundedRect(r, 3.0, 3.0);

        const QRectF bar(r.left() + 1.0, r.top() + 1.0, r.width() - 2.0, qMax(3.0, r.height() * 0.34));
        p.setPen(Qt::NoPen);
        p.setBrush(m_accent);
        p.drawRoundedRect(bar, 2.0, 2.0);
        p.end();

        QPixmap pm = QPixmap::fromImage(img);
        pm.setDevicePixelRatio(dpr);
        return pm;
    }

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override
    {
        return scaledPixmap(size, mode, state, 1.0);
    }

    void paint(QPainter* painter, const QRect& rect, QIcon::Mode mode,
               QIcon::State state) override
    {
        if (!painter || !rect.isValid())
            return;
        const qreal dpr =
            (painter->device() && painter->device()->devicePixelRatioF() > 0.0)
                ? painter->device()->devicePixelRatioF()
                : 1.0;
        const QSize physSize(qMax(1, qRound(rect.width() * dpr)),
                             qMax(1, qRound(rect.height() * dpr)));
        painter->drawPixmap(rect, scaledPixmap(physSize, mode, state, dpr));
    }

  private:
    QColor m_bg;
    QColor m_accent;
    QColor m_border;
};
} // namespace

QByteArray ThemedIcon::resolveThemedSvg(const QByteArray& rawSvg, const QString& themeName)
{
    const QString theme = StyleManager::normalizeThemeName(themeName);
    QString svg = QString::fromUtf8(rawSvg);
    if (theme == QLatin1String("light"))
    {
        replaceCaseInsensitive(svg, QLatin1String("#1a3554"), QLatin1String("#233B57"));
        return svg.toUtf8();
    }

    if (theme == QLatin1String("blue"))
    {
        // 深蓝主题（#dfecfa 冰蓝工具栏）下结构线收敛为深海蓝灰，与深蓝文字 #103259 协调
        replaceCaseInsensitive(svg, QLatin1String("#1a3554"), QLatin1String("#18365A"));
        replaceCaseInsensitive(svg, QLatin1String("#334155"), QLatin1String("#1E3A5F"));
        replaceCaseInsensitive(svg, QLatin1String("#64748b"), QLatin1String("#4A6C91"));
        replaceCaseInsensitive(svg, QLatin1String("#1e64a8"), QLatin1String("#155BB5"));
        replaceCaseInsensitive(svg, QLatin1String("#3b82d6"), QLatin1String("#2E78D2"));
        replaceCaseInsensitive(svg, QLatin1String("#1b8a7f"), QLatin1String("#127A70"));
        replaceCaseInsensitive(svg, QLatin1String("#c47a1e"), QLatin1String("#B86B14"));
        replaceCaseInsensitive(svg, QLatin1String("#c94a4a"), QLatin1String("#C23E3E"));
        replaceCaseInsensitive(svg, QLatin1String("#d4a72c"), QLatin1String("#C89B1E"));
        replaceCaseInsensitive(svg, QLatin1String("#f8fbff"), QLatin1String("#F4F9FF"));
        replaceCaseInsensitive(svg, QLatin1String("#e8f1fa"), QLatin1String("#DCEBFA"));
        replaceCaseInsensitive(svg, QLatin1String("#c2d5e8"), QLatin1String("#B7CEE5"));
        replaceCaseInsensitive(svg, QLatin1String("#d5f0e9"), QLatin1String("#CDECE4"));
        replaceCaseInsensitive(svg, QLatin1String("#fce7cc"), QLatin1String("#FAE0BE"));
        replaceCaseInsensitive(svg, QLatin1String("#fadada"), QLatin1String("#F8D0D0"));
    }
    else if (theme == QLatin1String("dark"))
    {
        // 暗色主题（#242b32 深炭底）保留全部语义色并将浅色双色底填转为柔和深色表层
        replaceCaseInsensitive(svg, QLatin1String("#1a3554"), QLatin1String("#CBD5E1"));
        replaceCaseInsensitive(svg, QLatin1String("#334155"), QLatin1String("#CBD5E1"));
        replaceCaseInsensitive(svg, QLatin1String("#64748b"), QLatin1String("#94A3B8"));
        replaceCaseInsensitive(svg, QLatin1String("#1e64a8"), QLatin1String("#60A5FA"));
        replaceCaseInsensitive(svg, QLatin1String("#3b82d6"), QLatin1String("#7AB8FF"));
        replaceCaseInsensitive(svg, QLatin1String("#1b8a7f"), QLatin1String("#2DD4BF"));
        replaceCaseInsensitive(svg, QLatin1String("#c47a1e"), QLatin1String("#F59E0B"));
        replaceCaseInsensitive(svg, QLatin1String("#c94a4a"), QLatin1String("#F87171"));
        replaceCaseInsensitive(svg, QLatin1String("#d4a72c"), QLatin1String("#FACC15"));
        replaceCaseInsensitive(svg, QLatin1String("#f8fbff"), QLatin1String("#495E75"));
        replaceCaseInsensitive(svg, QLatin1String("#e8f1fa"), QLatin1String("#2E4257"));
        replaceCaseInsensitive(svg, QLatin1String("#c2d5e8"), QLatin1String("#374B60"));
        replaceCaseInsensitive(svg, QLatin1String("#d5f0e9"), QLatin1String("#1F4742"));
        replaceCaseInsensitive(svg, QLatin1String("#fce7cc"), QLatin1String("#4D3A24"));
        replaceCaseInsensitive(svg, QLatin1String("#fadada"), QLatin1String("#4D2E32"));

        // 兼容旧版未迁移的零星 SVG 颜色，防止暗色下隐身
        replaceCaseInsensitive(svg, QLatin1String("#475569"), QLatin1String("#CBD5E1"));
        replaceCaseInsensitive(svg, QLatin1String("#2f3a4a"), QLatin1String("#CBD5E1"));
        replaceCaseInsensitive(svg, QLatin1String("#5a7086"), QLatin1String("#CBD5E1"));
        replaceCaseInsensitive(svg, QLatin1String("#3478b5"), QLatin1String("#60A5FA"));
        replaceCaseInsensitive(svg, QLatin1String("#356793"), QLatin1String("#60A5FA"));
        replaceCaseInsensitive(svg, QLatin1String("#315f86"), QLatin1String("#60A5FA"));
    }
    return svg.toUtf8();
}

QIcon ThemedIcon::icon(const QString& resourcePath)
{
    if (resourcePath.isEmpty())
        return QIcon();
    const QString raster25d = resolveUnified25DPath(resourcePath);
    if (!raster25d.isEmpty())
        return QIcon(new ThemedRaster25DIconEngine(raster25d));
    if (resourcePath.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive) &&
        QFile::exists(resourcePath))
    {
        return QIcon(new ThemedSvgIconEngine(resourcePath));
    }
    return QIcon(resourcePath);
}

QIcon ThemedIcon::swatchIcon(const QColor& background, const QColor& accent, const QColor& border)
{
    return QIcon(new SwatchIconEngine(background, accent, border));
}

void ThemedIcon::clearCache()
{
    QPixmapCache::clear();
}
