#pragma once

// Internal module included by SMESHBridge.cpp inside its anonymous namespace.
// Encapsulates volume quality auditing, per-solid final algorithm/cell-count telemetry,
// interface conformity checks, and conformal mesh publication.

static void logMeshVolumeQuality(const SMESH_Mesh& mesh,
                                 const std::map<int, int>& shapeIdToSolidLabel,
                                 const std::function<void(const std::string&)>& logFn)
{
    auto* ds = mesh.GetMeshDS();
    if (!ds || !logFn) return;

    SMESH::Controls::AspectRatio3D ar3d;
    SMESH::Controls::BadOrientedVolume badOrient;
    ar3d.SetMesh(ds);
    badOrient.SetMesh(ds);

    std::int64_t badOrientCount = 0;
    std::int64_t arCount = 0;
    std::int64_t poor50 = 0;
    std::int64_t poor200 = 0;
    double maxAr3d = 0.0;
    double sumAr3d = 0.0;
    double maxHexAr = 0.0;
    double maxPrismAr = 0.0;
    double maxTetAr = 0.0;
    double maxPyrAr = 0.0;
    int worstSolidLabel = 0;

    auto qVolIt = ds->volumesIterator();
    while (qVolIt->more())
    {
        const auto* cell = qVolIt->next();
        if (!cell || cell->GetID() > (std::numeric_limits<long>::max)()) continue;
        const long cid = static_cast<long>(cell->GetID());
        if (badOrient.IsSatisfy(cid))
            ++badOrientCount;
        if (!ar3d.IsApplicable(cell))
            continue;
        const double ar = ar3d.GetValue(cid);
        if (!std::isfinite(ar) || ar <= 0.0)
            continue;

        sumAr3d += ar;
        ++arCount;
        if (ar > 50.0) ++poor50;
        if (ar > 200.0) ++poor200;
        if (ar > maxAr3d)
        {
            maxAr3d = ar;
            const auto slIt = shapeIdToSolidLabel.find(cell->GetShapeID());
            worstSolidLabel = (slIt != shapeIdToSolidLabel.end()) ? slIt->second : cell->GetShapeID();
        }
        switch (cell->GetEntityType())
        {
        case SMDSEntity_Hexa:
        case SMDSEntity_Quad_Hexa:
        case SMDSEntity_TriQuad_Hexa:
            maxHexAr = std::max(maxHexAr, ar);
            break;
        case SMDSEntity_Penta:
        case SMDSEntity_Quad_Penta:
        case SMDSEntity_BiQuad_Penta:
            maxPrismAr = std::max(maxPrismAr, ar);
            break;
        case SMDSEntity_Tetra:
        case SMDSEntity_Quad_Tetra:
            maxTetAr = std::max(maxTetAr, ar);
            break;
        case SMDSEntity_Pyramid:
        case SMDSEntity_Quad_Pyramid:
            maxPyrAr = std::max(maxPyrAr, ar);
            break;
        default:
            break;
        }
    }

    const double meanAr3d = arCount > 0 ? (sumAr3d / double(arCount)) : 0.0;
    auto fmtVal = [](double v) -> std::string {
        if (v <= 0.0) return "-";
        std::ostringstream oss;
        oss << std::fixed << std::setprecision(2) << v;
        return oss.str();
    };
    logFn("[SMESH Quality] 体积质量校验: BadOrientedVolume=" + std::to_string(badOrientCount) +
          ", maxAspectRatio3D=" + std::to_string(maxAr3d) +
          " (solid=" + std::to_string(worstSolidLabel) +
          ": hex=" + fmtVal(maxHexAr) +
          ", prism=" + fmtVal(maxPrismAr) +
          ", tet=" + fmtVal(maxTetAr) +
          ", pyr=" + fmtVal(maxPyrAr) + ")" +
          ", meanAspectRatio3D=" + std::to_string(meanAr3d) +
          ", poor(>50/>200)=" + std::to_string(poor50) + "/" + std::to_string(poor200));
}

static void logPerSolidFinalStats(const SMESH_Mesh& mesh,
                                  const std::vector<TopoDS_Shape>& solids,
                                  const std::set<int>& included,
                                  const std::map<int, std::pair<int, std::string>>& solidInfoByShapeId,
                                  const std::function<void(const std::string&)>& logFn)
{
    auto* ds = mesh.GetMeshDS();
    if (!ds || !logFn || included.empty()) return;

    struct SolidCellCounts
    {
        int orig = 0;
        std::string method = "Tet";
        std::int64_t hex = 0;
        std::int64_t prism = 0;
        std::int64_t tet = 0;
        std::int64_t pyr = 0;
        std::int64_t total() const { return hex + prism + tet + pyr; }
    };

    std::map<int, SolidCellCounts> byShapeId;
    for (int i : included)
    {
        if (i < 1 || i > int(solids.size())) continue;
        const int sid = ds->ShapeToIndex(solids[std::size_t(i - 1)]);
        if (sid <= 0) continue;
        SolidCellCounts sc;
        sc.orig = i;
        const auto infoIt = solidInfoByShapeId.find(sid);
        if (infoIt != solidInfoByShapeId.end() && !infoIt->second.second.empty())
            sc.method = infoIt->second.second;
        byShapeId[sid] = std::move(sc);
    }

    auto volIt = ds->volumesIterator();
    while (volIt->more())
    {
        const auto* cell = volIt->next();
        if (!cell) continue;
        const auto it = byShapeId.find(cell->GetShapeID());
        if (it == byShapeId.end()) continue;
        switch (cell->GetEntityType())
        {
        case SMDSEntity_Hexa:
        case SMDSEntity_Quad_Hexa:
        case SMDSEntity_TriQuad_Hexa:
            ++it->second.hex;
            break;
        case SMDSEntity_Penta:
        case SMDSEntity_Quad_Penta:
        case SMDSEntity_BiQuad_Penta:
            ++it->second.prism;
            break;
        case SMDSEntity_Tetra:
        case SMDSEntity_Quad_Tetra:
            ++it->second.tet;
            break;
        case SMDSEntity_Pyramid:
        case SMDSEntity_Quad_Pyramid:
            ++it->second.pyr;
            break;
        default:
            break;
        }
    }

    struct MethodAgg { int solids = 0; std::int64_t cells = 0; };
    std::map<std::string, MethodAgg> methodSummary;
    std::vector<SolidCellCounts> ordered;
    ordered.reserve(byShapeId.size());
    for (const auto& kv : byShapeId)
    {
        ordered.push_back(kv.second);
        auto& agg = methodSummary[kv.second.method];
        ++agg.solids;
        agg.cells += kv.second.total();
    }

    std::string summaryText = "[SMESH SolidStats] 分域算法与单元汇总 (solids=" + std::to_string(ordered.size()) + "):";
    for (const auto& ms : methodSummary)
    {
        summaryText += " " + ms.first + "=" + std::to_string(ms.second.solids) +
                       "(" + std::to_string(ms.second.cells) + ")";
    }
    logFn(summaryText);

    if (ordered.size() <= 32)
    {
        std::sort(ordered.begin(), ordered.end(), [](const SolidCellCounts& a, const SolidCellCounts& b) {
            return a.orig < b.orig;
        });
        for (const auto& sc : ordered)
        {
            logFn("[SMESH SolidStats] Solid=" + std::to_string(sc.orig) +
                  " algo=" + sc.method +
                  " cells=" + std::to_string(sc.total()) +
                  " (hex=" + std::to_string(sc.hex) +
                  ", prism=" + std::to_string(sc.prism) +
                  ", tet=" + std::to_string(sc.tet) +
                  ", pyr=" + std::to_string(sc.pyr) + ")");
        }
    }
    else
    {
        std::sort(ordered.begin(), ordered.end(), [](const SolidCellCounts& a, const SolidCellCounts& b) {
            if (a.total() != b.total()) return a.total() > b.total();
            return a.orig < b.orig;
        });
        const std::size_t topN = std::min<std::size_t>(ordered.size(), 10);
        for (std::size_t k = 0; k < topN; ++k)
        {
            const auto& sc = ordered[k];
            logFn("[SMESH SolidStats] TopSolid#" + std::to_string(k + 1) +
                  " Solid=" + std::to_string(sc.orig) +
                  " algo=" + sc.method +
                  " cells=" + std::to_string(sc.total()) +
                  " (hex=" + std::to_string(sc.hex) +
                  ", prism=" + std::to_string(sc.prism) +
                  ", tet=" + std::to_string(sc.tet) +
                  ", pyr=" + std::to_string(sc.pyr) + ")");
        }
    }
}

static void finalizeAndExportConformalMesh(
    SMESH_Mesh& mesh,
    const std::vector<TopoDS_Shape>& solids,
    const TopTools_IndexedMapOfShape& faces,
    const std::map<int, std::vector<int>>& owners,
    const std::set<int>& included,
    const std::set<int>& sweepOriginals,
    const std::map<int, int>& regions,
    const std::map<int, std::pair<int, std::string>>& solidInfoByShapeId,
    const std::map<int, std::string>& faceRoleByFaceId,
    const std::vector<std::pair<int, int>>& uiFaceMap,
    const CaeSMESHMixedRequest* request,
    CaeSMESHMixedResult* result,
    bool preferHex,
    std::int64_t sweptVolumesCount,
    std::int64_t tetVolumesCount,
    const std::function<void(const std::string&)>& log,
    CaeSMESHMeshCallback meshCallback = nullptr,
    void* meshCallbackContext = nullptr)
{
    result->sweptVolumes = sweptVolumesCount;
    result->tetVolumes = tetVolumesCount;
    countElements(mesh, result->elements);
    if (preferHex)
    {
        auto volumes = mesh.GetMeshDS()->volumesIterator();
        while (volumes->more())
        {
            const auto* cell = volumes->next();
            const auto type = cell->GetEntityType();
            if (type != SMDSEntity_Tetra && type != SMDSEntity_Pyramid &&
                type != SMDSEntity_Hexa && type != SMDSEntity_Penta)
                throw std::runtime_error("Hex-dominant/Tet policy violated: final mesh contains unsupported volume cells");
        }
        if (!sweepOriginals.empty() &&
            result->elements.hexahedra + result->elements.prisms == 0)
            throw std::runtime_error("Sweep preservation failed: final mesh contains no Hex/Prism although Sweep volumes were configured");
        log("Cell type check passed: Hex/Prism sweep + Tet/Pyramid remainder. Final Hex=" +
            std::to_string(result->elements.hexahedra) +
            ", Prism=" + std::to_string(result->elements.prisms) + ".");
        log("One parent SMESH_Mesh was used throughout; all SubMeshes were preconfigured before computation, then one native parent Compute managed dependencies; no staged Compute or automatic conversion/retry.");
    }

    const auto tVerifyStart = std::chrono::steady_clock::now();
    using Facet = std::array<smIdType, 5>;
    struct Interface { int face; std::set<int> expected; std::vector<int> actual; };
    std::map<Facet, Interface> interfaces;
    auto facetKey = [](const SMDS_MeshNode* const* nodes, int count) {
        Facet key{};
        if (count < 3 || count > 4) throw std::runtime_error("Only linear tri/quad interfaces are supported");
        key[0] = count;
        for (int i = 0; i < count; ++i) key[i + 1] = nodes[i]->GetID();
        std::sort(key.begin() + 1, key.begin() + 1 + count);
        return key;
    };
    for (const auto& entry : owners)
    {
        if (entry.second.size() != 2 || !included.count(entry.second[0]) || !included.count(entry.second[1])) continue;
        ++result->interfaceFaces;
        auto* sub = mesh.GetSubMesh(faces(entry.first))->GetSubMeshDS();
        if (!sub || sub->NbElements() == 0)
            throw std::runtime_error("Empty interface CAD face " + std::to_string(entry.first));
        auto it = sub->GetElements();
        while (it->more())
        {
            const auto* face = it->next();
            if (face->GetType() != SMDSAbs_Face) continue;
            std::vector<const SMDS_MeshNode*> nodes;
            for (int j = 0; j < face->NbNodes(); ++j) nodes.push_back(face->GetNode(j));
            Interface check{entry.first, {}, {}};
            for (int i : entry.second) check.expected.insert(mesh.GetMeshDS()->ShapeToIndex(solids[i - 1]));
            if (!interfaces.emplace(facetKey(nodes.data(), int(nodes.size())), check).second)
                throw std::runtime_error("Duplicate interface mesh face");
            ++result->interfaceElements;
        }
    }
    auto cells = mesh.GetMeshDS()->volumesIterator();
    while (cells->more())
    {
        const auto* cell = cells->next();
        SMDS_VolumeTool volume(cell);
        for (int f = 0; f < volume.NbFaces(); ++f)
        {
            auto it = interfaces.find(facetKey(volume.GetFaceNodes(f), volume.NbFaceNodes(f)));
            if (it != interfaces.end()) it->second.actual.push_back(cell->GetShapeID());
        }
    }
    for (const auto& entry : interfaces)
    {
        const auto& c = entry.second;
        if (c.actual.size() == 2 && std::set<int>(c.actual.begin(), c.actual.end()) == c.expected)
            ++result->matchedInterfaceElements;
        else
        {
            ++result->badInterfaceElements;
            if (result->badInterfaceElements <= 20)
                log("Bad interface CAD face=" + std::to_string(c.face) + ", adjacent volume cells=" + std::to_string(c.actual.size()));
        }
    }
    if (result->badInterfaceElements > 0)
    {
        auto describeSid = [&](int sid) -> std::string {
            auto it = solidInfoByShapeId.find(sid);
            if (it == solidInfoByShapeId.end()) return "sid=" + std::to_string(sid);
            return std::to_string(it->second.first) + "(" + it->second.second + ")";
        };
        auto faceRole = [&](int faceId) -> std::string {
            auto it = faceRoleByFaceId.find(faceId);
            return (it != faceRoleByFaceId.end() && !it->second.empty()) ? it->second : std::string("side/cap");
        };
        struct BadFaceSummary
        {
            std::set<int> expectedSids;
            int count = 0;
            int c0 = 0;
            int c1 = 0;
            int c2p = 0;
            int sampleNodes = 0;
            std::vector<int> sampleActualSids;
        };
        std::map<int, BadFaceSummary> badByFace;
        for (const auto& entry : interfaces)
        {
            const auto& c = entry.second;
            if (c.actual.size() == 2 && std::set<int>(c.actual.begin(), c.actual.end()) == c.expected)
                continue;
            auto& s = badByFace[c.face];
            if (s.count == 0)
            {
                s.expectedSids = c.expected;
                s.sampleNodes = int(entry.first[0]);
                s.sampleActualSids = c.actual;
            }
            ++s.count;
            if (c.actual.empty()) ++s.c0;
            else if (c.actual.size() == 1) ++s.c1;
            else ++s.c2p;
        }
        std::vector<std::pair<int, BadFaceSummary>> sortedBad(badByFace.begin(), badByFace.end());
        std::sort(sortedBad.begin(), sortedBad.end(),
                  [](const auto& a, const auto& b) { return a.second.count > b.second.count; });
        const int limit = std::min<int>(int(sortedBad.size()), 10);
        for (int k = 0; k < limit; ++k)
        {
            const int fid = sortedBad[k].first;
            const auto& s = sortedBad[k].second;
            std::string ownersDesc, actualDesc;
            for (int sid : s.expectedSids)
            {
                if (!ownersDesc.empty()) ownersDesc += ", ";
                ownersDesc += describeSid(sid);
            }
            for (int sid : s.sampleActualSids)
            {
                if (!actualDesc.empty()) actualDesc += ", ";
                actualDesc += describeSid(sid);
            }
            log("Bad interface summary CAD face=" + std::to_string(fid) +
                " role=" + faceRole(fid) +
                " badFacets=" + std::to_string(s.count) +
                " (actual0=" + std::to_string(s.c0) +
                ",actual1=" + std::to_string(s.c1) +
                ",actual2p=" + std::to_string(s.c2p) + ")" +
                " owners=[" + ownersDesc + "]" +
                " sampleFacetNodes=" + std::to_string(s.sampleNodes) +
                " actualOwners=[" + actualDesc + "]");
        }
    }
    log("Interface check: CAD faces=" + std::to_string(result->interfaceFaces) +
        ", facets=" + std::to_string(result->interfaceElements) +
        ", matched=" + std::to_string(result->matchedInterfaceElements) +
        ", bad=" + std::to_string(result->badInterfaceElements));
    log("[网格耗时][SMESH-共形校验] " + std::to_string(
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tVerifyStart).count()) + " ms");
    if (result->badInterfaceElements) throw std::runtime_error("Non-conforming interfaces detected; final mesh not published");
    if (!result->interfaceElements) log("No shared interfaces in this scope: conformity is NOT demonstrated.");
    if (!uiFaceMap.empty())
    {
        log("Native CAD face identity propagated: " + std::to_string(uiFaceMap.size()) +
            " SMESH ShapeID -> UI face relations");
    }

    std::map<int, int> labelForShape;
    {
        std::map<int, double> cadVolumes;
        std::map<int, double> meshVolumes;
        for (int i : included)
        {
            const int shapeId = mesh.GetMeshDS()->ShapeToIndex(solids[i - 1]);
            if (shapeId <= 0)
                throw std::runtime_error("Mixed volume audit: partition solid has no ShapeID");
            GProp_GProps props;
            BRepGProp::VolumeProperties(solids[i - 1], props);
            const double cad = std::abs(props.Mass());
            if (!std::isfinite(cad) || cad <= 0.0)
                throw std::runtime_error("Mixed volume audit: invalid CAD solid volume");
            cadVolumes[shapeId] = cad;
            labelForShape[shapeId] = i;
        }
        std::int64_t invalidCells = 0;
        std::int64_t unassignedCells = 0;
        std::set<int> invalidVolumeSolids;
        auto volumeIt = mesh.GetMeshDS()->volumesIterator();
        while (volumeIt->more())
        {
            const auto* cell = volumeIt->next();
            if (!cell) continue;
            const int shapeId = cell->GetShapeID();
            if (!cadVolumes.count(shapeId)) { ++unassignedCells; continue; }
            SMDS_VolumeTool tool(cell);
            const double volume = tool.GetSize();
            if (!std::isfinite(volume) || volume <= 0.0)
            {
                ++invalidCells;
                invalidVolumeSolids.insert(labelForShape[shapeId]);
                continue;
            }
            meshVolumes[shapeId] += volume;
        }
        if (invalidCells || unassignedCells)
        {
            std::string badTags;
            for (int sid : invalidVolumeSolids)
                badTags += " [original solid=" + std::to_string(sid) + "]";
            throw std::runtime_error("Mixed volume audit: invalid/unassigned cells=" +
                std::to_string(invalidCells) + "/" + std::to_string(unassignedCells) + badTags);
        }
        double worstError = 0.0;
        int worstSolid = 0;
        std::vector<int> failingVolumeSolids;
        for (const auto& item : cadVolumes)
        {
            const double ratio = std::abs(meshVolumes[item.first] - item.second) / item.second;
            if (ratio > worstError) { worstError = ratio; worstSolid = labelForShape[item.first]; }
            if (ratio > 0.10) failingVolumeSolids.push_back(labelForShape[item.first]);
        }
        log("CAD volume audit: worst solid=" + std::to_string(worstSolid) +
            " relative error=" + std::to_string(worstError * 100.0) + "%");
        if (worstError > 0.10)
        {
            std::sort(failingVolumeSolids.begin(), failingVolumeSolids.end());
            failingVolumeSolids.erase(std::unique(failingVolumeSolids.begin(), failingVolumeSolids.end()),
                                      failingVolumeSolids.end());
            std::string failedTags;
            for (int sid : failingVolumeSolids)
                failedTags += " [original solid=" + std::to_string(sid) + "]";
            log("WARNING: mixed CAD/mesh volume difference exceeds 10%" + failedTags +
                " (coarse curved discretization is retained and published).");
        }
        else if (worstError > 0.02)
            log("WARNING: mixed CAD/mesh solid-volume difference exceeds 2%; inspect small curved features.");
    }

    logMeshVolumeQuality(mesh, labelForShape, log);
    logPerSolidFinalStats(mesh, solids, included, solidInfoByShapeId, log);
    checkNativeCancel("cancelled before conformal VTK export");
    if (meshCallback)
        exportMeshToMemory(mesh, regions, 3, meshCallback, meshCallbackContext);
    if (request->vtkPathUtf8 && *request->vtkPathUtf8)
        writeLegacyVtk(mesh, utf8Path(request->vtkPathUtf8), regions, false, uiFaceMap, true);
    log("SUCCESS: mixed mesh published; sweep=" + std::to_string(result->sweptVolumes) +
        ", remaining=" + std::to_string(result->tetVolumes) + ", hex=" + std::to_string(result->elements.hexahedra) +
        ", prism=" + std::to_string(result->elements.prisms) + ", tet=" + std::to_string(result->elements.tetrahedra) +
        ", pyramid=" + std::to_string(result->elements.pyramids));
}
