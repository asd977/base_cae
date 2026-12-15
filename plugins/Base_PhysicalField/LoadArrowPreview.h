#pragma once

#include <PickManager.h>

#include <QString>
#include <array>

class LoadArrowPreview
{
  public:
    static void showBoundaryVectorPreview(const QString& propId, const QString& title,
                                          const QString& domain, const QString& uuid,
                                          PickMode mode, double fx, double fy, double fz,
                                          const std::array<unsigned char, 3>& rgb);

    static void showNodeVectorPreview(const QString& propId, const QString& title,
                                      const QString& domain, const QString& uuid,
                                      double fx, double fy, double fz,
                                      const std::array<unsigned char, 3>& rgb,
                                      bool globalFallbackWhenEmpty = false);

    static void showTrapezoidalPreview(const QString& propId, const QString& title,
                                       const QString& domain, const QString& uuid,
                                       PickMode mode, int idir, double height, double rho,
                                       double pgrout, int verticalAxis);

    static void clear(const QString& propId, bool renderNow = true);
};
