#pragma once

#include <core_global.h>

#include <QByteArray>
#include <QColor>
#include <QIcon>
#include <QString>

/**
 * @brief 三主题（浅灰 / 深蓝 / 暗色）自适应 HiDPI 矢量 SVG 图标引擎。
 *
 * 所有业务 SVG 使用统一语义色板（中性岩板灰主轮廓 + 克制工程语义点缀色），
 * 绘制时按当前主题与物理像素倍率（devicePixelRatio）实时光栅化并缓存，
 * 避免 1x 位图发虚，也避免暗色模式下整张图标被单色覆盖丢失细节。
 */
class CORE_EXPORT ThemedIcon
{
  public:
    static QIcon icon(const QString& resourcePath);
    static QIcon swatchIcon(const QColor& background, const QColor& accent,
                            const QColor& border);
    static QByteArray resolveThemedSvg(const QByteArray& rawSvg, const QString& themeName);
    static void clearCache();
};
