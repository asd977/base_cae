#pragma once

#include <struct/MeshMap.h>
#include <vtkCell.h>
#include <vtkCellData.h>
#include <vtkCellType.h>
#include <vtkDataArray.h>
#include <vtkFieldData.h>
#include <vtkIdList.h>
#include <vtkIdTypeArray.h>
#include <vtkIntArray.h>
#include <vtkPoints.h>
#include <vtkSmartPointer.h>
#include <vtkStringArray.h>
#include <vtkUnstructuredGrid.h>

#include <QMap>
#include <QSet>
#include <QString>

#include <algorithm>
#include <string>
#include <vector>

class SmeshGridMerger
{
public:
    enum class MaterialMode { PreserveRetained, AssignByRegion };

    static void countCellTypes(vtkUnstructuredGrid* grid,
                               qint64& hexahedra,
                               qint64& tetrahedra,
                               qint64& prisms,
                               qint64& pyramids)
    {
        hexahedra = 0;
        tetrahedra = 0;
        prisms = 0;
        pyramids = 0;
        if (!grid)
            return;
        const vtkIdType n = grid->GetNumberOfCells();
        for (vtkIdType i = 0; i < n; ++i)
        {
            switch (grid->GetCellType(i))
            {
            case VTK_HEXAHEDRON:
                ++hexahedra;
                break;
            case VTK_TETRA:
            case VTK_QUADRATIC_TETRA:
                ++tetrahedra;
                break;
            case VTK_WEDGE:
                ++prisms;
                break;
            case VTK_PYRAMID:
                ++pyramids;
                break;
            default:
                break;
            }
        }
    }

    static vtkSmartPointer<vtkUnstructuredGrid> mergeBySrcPart(vtkUnstructuredGrid* baseGrid,
                                                             vtkUnstructuredGrid* incomingGrid,
                                                             const QSet<int>& replacedSrcParts,
                                                             QString* errMsg = nullptr,
                                                             MaterialMode materialMode = MaterialMode::PreserveRetained)
    {
        auto fail = [&](const QString& msg) -> vtkSmartPointer<vtkUnstructuredGrid> {
            if (errMsg)
                *errMsg = msg;
            return nullptr;
        };

        if (!incomingGrid || incomingGrid->GetNumberOfCells() <= 0 || !incomingGrid->GetPoints())
            return fail(QStringLiteral("待合并的域网格为空或无效。"));

        if (!baseGrid || baseGrid->GetNumberOfCells() <= 0 || !baseGrid->GetPoints())
        {
            auto copy = vtkSmartPointer<vtkUnstructuredGrid>::New();
            copy->DeepCopy(incomingGrid);
            const vtkIdType nCells = copy->GetNumberOfCells();
            if (auto* elemId = vtkIntArray::SafeDownCast(copy->GetCellData()->GetArray("elem_id")))
            {
                elemId->SetNumberOfTuples(nCells);
                for (vtkIdType i = 0; i < nCells; ++i)
                    elemId->SetValue(i, static_cast<int>(i) + 1);
            }
            if (auto* origIds = vtkIdTypeArray::SafeDownCast(copy->GetCellData()->GetArray("vtkOriginalCellIds")))
            {
                origIds->SetNumberOfTuples(nCells);
                for (vtkIdType i = 0; i < nCells; ++i)
                    origIds->SetValue(i, i);
            }
            return copy;
        }

        auto* baseSrcPart = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("src_part"));
        auto* incSrcPart = vtkDataArray::SafeDownCast(incomingGrid->GetCellData()->GetArray("src_part"));

        QSet<int> effectiveReplaced = replacedSrcParts;
        const vtkIdType incCellCount = incomingGrid->GetNumberOfCells();
        if (incSrcPart)
        {
            for (vtkIdType c = 0; c < incCellCount; ++c)
            {
                const int sp = static_cast<int>(incSrcPart->GetTuple1(c));
                if (sp > 0)
                    effectiveReplaced.insert(sp);
            }
        }

        auto merged = vtkSmartPointer<vtkUnstructuredGrid>::New();
        auto mergedPoints = vtkSmartPointer<vtkPoints>::New();
        mergedPoints->SetDataTypeToDouble();

        const vtkIdType baseNumPts = baseGrid->GetNumberOfPoints();
        const vtkIdType incNumPts = incomingGrid->GetNumberOfPoints();
        std::vector<vtkIdType> basePtMap(static_cast<std::size_t>(baseNumPts), -1);
        std::vector<vtkIdType> incPtMap(static_cast<std::size_t>(incNumPts), -1);

        struct CellRef
        {
            bool fromIncoming = false;
            vtkIdType srcCid = -1;
            int srcPart = 0;
            int matype = 3;
            int originalMatype = 3;
            int layer = 1;
            int ketype = 0;
            int tail1 = 0;
            int tail2 = 0;
            int barGroup = 0;
            std::string barGroupName;
            std::string barPlacementUuid;
            std::string groupName;
        };

        std::vector<CellRef> refs;
        const vtkIdType baseCellCount = baseGrid->GetNumberOfCells();
        refs.reserve(static_cast<std::size_t>(baseCellCount + incCellCount));
        merged->Allocate(baseCellCount + incCellCount);

        auto* baseMatype = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("MATYPE"));
        auto* baseOriginalMatype = baseGrid->GetCellData()->GetArray(kOriginalMatypeCategory);
        auto* baseLayer = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("LAYER"));
        auto* baseKetype = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("KETYPE"));
        auto* baseTail1 = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("TAIL1"));
        auto* baseTail2 = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("TAIL2"));
        auto* baseBarGroup = vtkDataArray::SafeDownCast(baseGrid->GetCellData()->GetArray("BAR_GROUP"));
        auto* baseBarGroupName = vtkStringArray::SafeDownCast(baseGrid->GetCellData()->GetAbstractArray("BAR_GROUP_NAME"));
        auto* baseBarPlacementUuid = vtkStringArray::SafeDownCast(baseGrid->GetCellData()->GetAbstractArray("BAR_PLACEMENT_UUID"));
        auto* baseGroupName = vtkStringArray::SafeDownCast(baseGrid->GetCellData()->GetAbstractArray("GroupName"));

        auto* incMatype = vtkDataArray::SafeDownCast(incomingGrid->GetCellData()->GetArray("MATYPE"));
        auto* incomingOriginalMatype = incomingGrid->GetCellData()->GetArray(kOriginalMatypeCategory);
        auto* incLayer = vtkDataArray::SafeDownCast(incomingGrid->GetCellData()->GetArray("LAYER"));
        auto* incKetype = vtkDataArray::SafeDownCast(incomingGrid->GetCellData()->GetArray("KETYPE"));
        auto* incTail1 = vtkDataArray::SafeDownCast(incomingGrid->GetCellData()->GetArray("TAIL1"));
        auto* incTail2 = vtkDataArray::SafeDownCast(incomingGrid->GetCellData()->GetArray("TAIL2"));
        auto* incGroupName = vtkStringArray::SafeDownCast(incomingGrid->GetCellData()->GetAbstractArray("GroupName"));

        auto appendCell = [&](vtkUnstructuredGrid* srcGrid,
                              vtkIdType srcCid,
                              std::vector<vtkIdType>& ptMap,
                              vtkSmartPointer<vtkIdList>& scratch) {
            vtkCell* cell = srcGrid->GetCell(srcCid);
            if (!cell)
                return false;
            const vtkIdType nPts = cell->GetNumberOfPoints();
            scratch->SetNumberOfIds(nPts);
            for (vtkIdType k = 0; k < nPts; ++k)
            {
                const vtkIdType oldPt = cell->GetPointId(k);
                if (oldPt < 0 || static_cast<std::size_t>(oldPt) >= ptMap.size())
                    return false;
                vtkIdType mapped = ptMap[static_cast<std::size_t>(oldPt)];
                if (mapped < 0)
                {
                    double xyz[3]{};
                    srcGrid->GetPoint(oldPt, xyz);
                    mapped = mergedPoints->InsertNextPoint(xyz);
                    ptMap[static_cast<std::size_t>(oldPt)] = mapped;
                }
                scratch->SetId(k, mapped);
            }
            merged->InsertNextCell(cell->GetCellType(), scratch);
            return true;
        };

        auto scratch = vtkSmartPointer<vtkIdList>::New();

        // Pass 1: retained cells from baseGrid.
        for (vtkIdType cid = 0; cid < baseCellCount; ++cid)
        {
            const int sp = baseSrcPart ? static_cast<int>(baseSrcPart->GetTuple1(cid)) : 0;
            if (sp > 0 && effectiveReplaced.contains(sp))
                continue;
            if (!appendCell(baseGrid, cid, basePtMap, scratch))
                return fail(QStringLiteral("合并基础网格单元时发生节点映射错误。"));
            CellRef ref;
            ref.fromIncoming = false;
            ref.srcCid = cid;
            ref.srcPart = sp;
            ref.matype = baseMatype ? static_cast<int>(baseMatype->GetTuple1(cid)) : 3;
            ref.originalMatype = baseOriginalMatype ? static_cast<int>(baseOriginalMatype->GetTuple1(cid)) : ref.matype;
            ref.layer = baseLayer ? static_cast<int>(baseLayer->GetTuple1(cid)) : 1;
            ref.ketype = baseKetype ? static_cast<int>(baseKetype->GetTuple1(cid)) : 0;
            ref.tail1 = baseTail1 ? static_cast<int>(baseTail1->GetTuple1(cid)) : 0;
            ref.tail2 = baseTail2 ? static_cast<int>(baseTail2->GetTuple1(cid)) : 0;
            ref.barGroup = baseBarGroup && cid < baseBarGroup->GetNumberOfTuples()
                               ? static_cast<int>(baseBarGroup->GetTuple1(cid))
                               : 0;
            if (baseBarGroupName && cid < baseBarGroupName->GetNumberOfValues())
                ref.barGroupName = baseBarGroupName->GetValue(cid);
            if (baseBarPlacementUuid && cid < baseBarPlacementUuid->GetNumberOfValues())
                ref.barPlacementUuid = baseBarPlacementUuid->GetValue(cid);
            if (baseGroupName && cid < baseGroupName->GetNumberOfValues())
                ref.groupName = baseGroupName->GetValue(cid);
            refs.push_back(std::move(ref));
        }

        // Pass 2: all cells from incomingGrid.
        for (vtkIdType cid = 0; cid < incCellCount; ++cid)
        {
            if (!appendCell(incomingGrid, cid, incPtMap, scratch))
                return fail(QStringLiteral("合并新增域网格单元时发生节点映射错误。"));
            CellRef ref;
            ref.fromIncoming = true;
            ref.srcCid = cid;
            ref.srcPart = incSrcPart ? static_cast<int>(incSrcPart->GetTuple1(cid)) : 0;
            ref.matype = incMatype ? static_cast<int>(incMatype->GetTuple1(cid)) : 3;
            ref.originalMatype = incomingOriginalMatype ? static_cast<int>(incomingOriginalMatype->GetTuple1(cid)) : ref.matype;
            ref.layer = incLayer ? static_cast<int>(incLayer->GetTuple1(cid)) : 1;
            ref.ketype = incKetype ? static_cast<int>(incKetype->GetTuple1(cid)) : 0;
            ref.tail1 = incTail1 ? static_cast<int>(incTail1->GetTuple1(cid)) : 0;
            ref.tail2 = incTail2 ? static_cast<int>(incTail2->GetTuple1(cid)) : 0;
            if (incGroupName && cid < incGroupName->GetNumberOfValues())
                ref.groupName = incGroupName->GetValue(cid);
            refs.push_back(std::move(ref));
        }

        merged->SetPoints(mergedPoints);
        const vtkIdType totalCells = static_cast<vtkIdType>(refs.size());
        if (totalCells == 0)
            return fail(QStringLiteral("合并后的网格没有任何单元。"));

        // Deterministic MATYPE assignment clamped within [3, 300], keeping exact src_part IDs.
        constexpr int kMinMatype = 3;
        constexpr int kMaxMatype = 300;
        constexpr int kMatypeSpan = kMaxMatype - kMinMatype + 1;

        QSet<int> uniqueSrcParts;
        for (const auto& ref : refs)
        {
            if (ref.srcPart > 0)
                uniqueSrcParts.insert(ref.srcPart);
        }
        QList<int> sortedSrcParts = uniqueSrcParts.values();
        std::sort(sortedSrcParts.begin(), sortedSrcParts.end());
        QMap<int, int> srcPartToMatype;
        for (int i = 0; i < sortedSrcParts.size(); ++i)
            srcPartToMatype.insert(sortedSrcParts[i], kMinMatype + (i % kMatypeSpan));

        // Pass 3: CellData arrays matching SmeshMeshGenerator::addDefaultArrays schema.
        auto matype = vtkSmartPointer<vtkIntArray>::New();
        matype->SetName("MATYPE");
        auto originalMatype = vtkSmartPointer<vtkIntArray>::New();
        originalMatype->SetName(kOriginalMatypeCategory);
        auto layer = vtkSmartPointer<vtkIntArray>::New();
        layer->SetName("LAYER");
        auto ketype = vtkSmartPointer<vtkIntArray>::New();
        ketype->SetName("KETYPE");
        auto elemId = vtkSmartPointer<vtkIntArray>::New();
        elemId->SetName("elem_id");
        auto srcPart = vtkSmartPointer<vtkIntArray>::New();
        srcPart->SetName("src_part");
        auto tail1 = vtkSmartPointer<vtkIntArray>::New();
        tail1->SetName("TAIL1");
        auto tail2 = vtkSmartPointer<vtkIntArray>::New();
        tail2->SetName("TAIL2");
        auto originalCellIds = vtkSmartPointer<vtkIdTypeArray>::New();
        originalCellIds->SetName("vtkOriginalCellIds");
        auto groupName = vtkSmartPointer<vtkStringArray>::New();
        groupName->SetName("GroupName");
        const bool keepBarMetadata = baseBarGroup != nullptr || baseBarGroupName != nullptr ||
                                     baseBarPlacementUuid != nullptr;
        auto barGroup = vtkSmartPointer<vtkIntArray>::New();
        barGroup->SetName("BAR_GROUP");
        auto barGroupName = vtkSmartPointer<vtkStringArray>::New();
        barGroupName->SetName("BAR_GROUP_NAME");
        auto barPlacementUuid = vtkSmartPointer<vtkStringArray>::New();
        barPlacementUuid->SetName("BAR_PLACEMENT_UUID");

        matype->SetNumberOfTuples(totalCells);
        const bool keepOriginalMatype = materialMode == MaterialMode::PreserveRetained &&
                                        (baseOriginalMatype || incomingOriginalMatype);
        if (keepOriginalMatype)
            originalMatype->SetNumberOfTuples(totalCells);
        layer->SetNumberOfTuples(totalCells);
        ketype->SetNumberOfTuples(totalCells);
        elemId->SetNumberOfTuples(totalCells);
        srcPart->SetNumberOfTuples(totalCells);
        tail1->SetNumberOfTuples(totalCells);
        tail2->SetNumberOfTuples(totalCells);
        originalCellIds->SetNumberOfTuples(totalCells);
        groupName->SetNumberOfValues(totalCells);
        if (keepBarMetadata)
        {
            barGroup->SetNumberOfTuples(totalCells);
            barGroupName->SetNumberOfValues(totalCells);
            barPlacementUuid->SetNumberOfValues(totalCells);
        }

        for (vtkIdType cid = 0; cid < totalCells; ++cid)
        {
            const auto& ref = refs[static_cast<std::size_t>(cid)];
            const bool retained = materialMode == MaterialMode::PreserveRetained && !ref.fromIncoming;
            const int mappedMatype = ref.srcPart > 0
                ? srcPartToMatype.value(ref.srcPart, kMinMatype)
                : std::clamp(ref.matype, kMinMatype, kMaxMatype);
            matype->SetValue(cid, retained ? ref.matype : mappedMatype);
            if (keepOriginalMatype)
                originalMatype->SetValue(cid, retained || incomingOriginalMatype ? ref.originalMatype : mappedMatype);
            // 保留负施工/开挖/锚杆安装层号，仅将非法 0 值规整为默认第 1 层。
            layer->SetValue(cid, ref.layer != 0 ? ref.layer : 1);
            ketype->SetValue(cid, ref.ketype);
            elemId->SetValue(cid, static_cast<int>(cid) + 1);
            srcPart->SetValue(cid, ref.srcPart);
            tail1->SetValue(cid, ref.tail1);
            tail2->SetValue(cid, ref.tail2);
            originalCellIds->SetValue(cid, cid);
            groupName->SetValue(cid, ref.groupName);
            if (keepBarMetadata)
            {
                barGroup->SetValue(cid, ref.barGroup);
                barGroupName->SetValue(cid, ref.barGroupName);
                barPlacementUuid->SetValue(cid, ref.barPlacementUuid);
            }
        }

        merged->GetCellData()->AddArray(matype);
        if (keepOriginalMatype)
            merged->GetCellData()->AddArray(originalMatype);
        merged->GetCellData()->AddArray(layer);
        merged->GetCellData()->AddArray(ketype);
        merged->GetCellData()->AddArray(elemId);
        merged->GetCellData()->AddArray(srcPart);
        merged->GetCellData()->AddArray(tail1);
        merged->GetCellData()->AddArray(tail2);
        merged->GetCellData()->AddArray(originalCellIds);
        merged->GetCellData()->AddArray(groupName);
        if (keepBarMetadata)
        {
            merged->GetCellData()->AddArray(barGroup);
            merged->GetCellData()->AddArray(barGroupName);
            merged->GetCellData()->AddArray(barPlacementUuid);
        }

        // Pass 4: Merge FieldData "SmeshBoundaryFacets" with remapped point IDs.
        auto* baseFacets = vtkIntArray::SafeDownCast(baseGrid->GetFieldData()->GetArray("SmeshBoundaryFacets"));
        auto* incFacets = vtkIntArray::SafeDownCast(incomingGrid->GetFieldData()->GetArray("SmeshBoundaryFacets"));
        if (baseFacets || incFacets)
        {
            auto mergedFacets = vtkSmartPointer<vtkIntArray>::New();
            mergedFacets->SetName("SmeshBoundaryFacets");
            mergedFacets->SetNumberOfComponents(23);

            auto appendFacets = [&](vtkIntArray* srcFacets, const std::vector<vtkIdType>& ptMap) {
                if (!srcFacets || srcFacets->GetNumberOfComponents() != 23)
                    return;
                const vtkIdType count = srcFacets->GetNumberOfTuples();
                for (vtkIdType t = 0; t < count; ++t)
                {
                    int row[23]{};
                    srcFacets->GetTypedTuple(t, row);
                    const int nbNodes = row[2];
                    if (nbNodes <= 0 || nbNodes > 20)
                        continue;
                    bool valid = true;
                    for (int k = 0; k < nbNodes; ++k)
                    {
                        const vtkIdType oldPt = row[3 + k];
                        if (oldPt < 0 || static_cast<std::size_t>(oldPt) >= ptMap.size())
                        {
                            valid = false;
                            break;
                        }
                        const vtkIdType mappedPt = ptMap[static_cast<std::size_t>(oldPt)];
                        if (mappedPt < 0)
                        {
                            valid = false;
                            break;
                        }
                        row[3 + k] = static_cast<int>(mappedPt);
                    }
                    if (valid)
                        mergedFacets->InsertNextTypedTuple(row);
                }
            };

            appendFacets(baseFacets, basePtMap);
            appendFacets(incFacets, incPtMap);
            if (mergedFacets->GetNumberOfTuples() > 0)
                merged->GetFieldData()->AddArray(mergedFacets);
        }

        return merged;
    }
};
