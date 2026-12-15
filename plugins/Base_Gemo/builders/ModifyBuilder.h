#pragma once

#include <geometry_global.h>
#include <QString>
#include <QVector>
#include <TopoDS_Shape.hxx>

class GEOMETRY_EXPORT ModifyBuilder
{
public:
    struct SewReport
    {
        int inputFaces = 0;
        int inputSolids = 0;
        int outputSolids = 0;
        int outputShells = 0;
        int outputFaces = 0;
        int freeEdges = 0;
        double usedTolerance = 0.0;
        bool createdSolid = false;
        QString summary;
    };

    static bool buildFilletShape(const QString& sourceUuid, double radius,
                                 const QString& edgeSelection, TopoDS_Shape& result,
                                 QString* message = nullptr);
    static bool buildChamferShape(const QString& sourceUuid, double distance,
                                  const QString& edgeSelection, TopoDS_Shape& result,
                                  QString* message = nullptr);
    static bool buildSplitShape(const QString& sourceUuid, const QString& toolUuid,
                                TopoDS_Shape& result, QString* message = nullptr);
    static bool sewShape(const TopoDS_Shape& source,
                         bool createSolid,
                         bool autoTolerance,
                         double tolerance,
                         TopoDS_Shape& result,
                         SewReport* report = nullptr,
                         QString* message = nullptr);
    static bool buildSewShape(const QStringList& sourceUuids,
                              bool createSolid,
                              bool autoTolerance,
                              double tolerance,
                              TopoDS_Shape& result,
                              SewReport* report = nullptr,
                              QString* message = nullptr);
    static QVector<TopoDS_Shape> splitResultParts(const TopoDS_Shape& shape);

    static bool recreateFillet(const QString& uuid, const QString& name,
                               const QString& sourceUuid, double radius,
                               const QString& edgeSelection = QString());
    static bool recreateChamfer(const QString& uuid, const QString& name,
                                const QString& sourceUuid, double distance,
                                const QString& edgeSelection = QString());
    static bool recreateSplit(const QString& uuid, const QString& name,
                              const QString& sourceUuid, const QString& toolUuid);
    static bool recreateSplitPart(const QString& uuid, const QString& name,
                                  const QString& splitUuid, int partIndex);
    static bool recreateSew(const QString& uuid, const QString& name,
                            const QStringList& sourceUuids,
                            bool createSolid = true,
                            bool autoTolerance = true,
                            double tolerance = 1.0e-5,
                            SewReport* report = nullptr,
                            QString* message = nullptr);
};
