#pragma once

// Internal module included by SMESHBridge.cpp inside its anonymous namespace.
// Encapsulates cancellation scopes, concurrency guard, hypothesis/opt-step builders,
// sweep source quad repair, and split-pillar edge chain classification.

std::atomic<bool> g_netgenCancelRequested{false};
// Do not take ComputeLock from the UI thread: the worker owns it for the
// entire native Compute. Guard only the lifetime of active engine/mesh/algo handles.
std::recursive_mutex g_activeNetgenMutex;
SMESH_Gen* g_activeGen = nullptr;
SMESH_Mesh* g_activeMesh = nullptr;
TopoDS_Shape g_activeShape;
std::vector<SMESH_Algo*> g_activeNetgenAlgos;
bool g_computeInProgress = false;

void checkNativeCancel(const char* stage)
{
    if (g_netgenCancelRequested.load(std::memory_order_acquire))
        throw std::runtime_error(std::string("SMESH_CANCELLED: ") + (stage ? stage : "cancelled"));
}

class NativeCancelProgressIndicator final : public Message_ProgressIndicator
{
public:
    Standard_Boolean UserBreak() override
    {
        return g_netgenCancelRequested.load(std::memory_order_acquire) ? Standard_True : Standard_False;
    }
protected:
    void Show(const Message_ProgressScope&, const Standard_Boolean) override {}
};

// SALOME's SMESH_Gen::CancelCompute() sets _compute_canceled to abort the outer
// submesh loop, while each SMESH_Algo::CancelCompute() signals the active engine
// (including NETGEN's netgen::multithread.terminate). Only invoke while Compute()
// is actively executing; calling CancelCompute() on idle/already-computed algos
// can dereference cleared internal mesher pointers inside NETGENPlugin.
void cancelActiveNetgenAlgorithms()
{
    thread_local bool inCancel = false;
    if (inCancel)
        return;
    struct CancelGuard {
        bool& flag;
        explicit CancelGuard(bool& f) : flag(f) { flag = true; }
        ~CancelGuard() { flag = false; }
    } reentrancyGuard(inCancel);

    std::lock_guard<std::recursive_mutex> guard(g_activeNetgenMutex);
    if (!g_computeInProgress)
        return;
    if (g_activeGen && g_activeMesh && !g_activeShape.IsNull())
        g_activeGen->CancelCompute(*g_activeMesh, g_activeShape);
    for (SMESH_Algo* algorithm : g_activeNetgenAlgos)
        if (algorithm) algorithm->CancelCompute();
}

class NativeNetgenCancellationScope
{
public:
    NativeNetgenCancellationScope(SMESH_Gen* gen, SMESH_Mesh* mesh, const TopoDS_Shape& shape,
                                  const std::vector<std::unique_ptr<SMESH_Hypothesis>>& hypotheses)
    {
        std::lock_guard<std::recursive_mutex> guard(g_activeNetgenMutex);
        g_activeGen = gen;
        g_activeMesh = mesh;
        g_activeShape = shape;
        for (const auto& hypothesis : hypotheses) {
            if (SMESH_Algo* algorithm = dynamic_cast<SMESH_Algo*>(hypothesis.get()))
                g_activeNetgenAlgos.push_back(algorithm);
        }
    }
    void updateShape(const TopoDS_Shape& shape)
    {
        std::lock_guard<std::recursive_mutex> guard(g_activeNetgenMutex);
        g_activeShape = shape;
        if (g_computeInProgress && g_netgenCancelRequested.load(std::memory_order_acquire)) {
            if (g_activeGen && g_activeMesh && !g_activeShape.IsNull())
                g_activeGen->CancelCompute(*g_activeMesh, g_activeShape);
            for (SMESH_Algo* algorithm : g_activeNetgenAlgos)
                if (algorithm) algorithm->CancelCompute();
        }
    }
    ~NativeNetgenCancellationScope()
    {
        std::lock_guard<std::recursive_mutex> guard(g_activeNetgenMutex);
        g_computeInProgress = false;
        g_activeGen = nullptr;
        g_activeMesh = nullptr;
        g_activeShape.Nullify();
        g_activeNetgenAlgos.clear();
    }
    NativeNetgenCancellationScope(const NativeNetgenCancellationScope&) = delete;
    NativeNetgenCancellationScope& operator=(const NativeNetgenCancellationScope&) = delete;
};

template <typename... Args>
bool runCancellableCompute(SMESH_Gen* gen, SMESH_Mesh& mesh, const TopoDS_Shape& shape,
                           NativeNetgenCancellationScope& cancelScope, Args&&... args)
{
    checkNativeCancel("cancelled before SMESH Compute");
    gen->PrepareCompute(mesh, shape);
    cancelScope.updateShape(shape);
    struct ActiveComputeGuard {
        ActiveComputeGuard() {
            std::lock_guard<std::recursive_mutex> guard(g_activeNetgenMutex);
            g_computeInProgress = true;
        }
        ~ActiveComputeGuard() {
            std::lock_guard<std::recursive_mutex> guard(g_activeNetgenMutex);
            g_computeInProgress = false;
        }
    } activeGuard;
    checkNativeCancel("cancelled before SMESH Compute");
    const bool ok = gen->Compute(mesh, shape, std::forward<Args>(args)...);
    checkNativeCancel("SMESH Compute cancelled");
    return ok;
}

template <typename Hypothesis, typename = void>
struct HasNativeNetgenThreads : std::false_type {};

template <typename Hypothesis>
struct HasNativeNetgenThreads<Hypothesis, std::void_t<decltype(
    std::declval<Hypothesis&>().SetNbThreads(1))>> : std::true_type {};

int requestedNetgenThreads()
{
    const unsigned int detected = std::thread::hardware_concurrency();
    const int suggested = std::clamp(static_cast<int>(detected ? detected : 1u), 1, 8);
    const char* raw = std::getenv("CAE_SMESH_NETGEN_THREADS");
    if (!raw || !*raw) return suggested;
    char* end = nullptr;
    const long count = std::strtol(raw, &end, 10);
    if (end == raw || *end != '\0' || count < 1 || count > 64)
        throw std::invalid_argument("CAE_SMESH_NETGEN_THREADS must be an integer from 1 to 64");
    return static_cast<int>(count);
}

template <typename Hypothesis>
bool configureNativeNetgenThreads(Hypothesis* hyp, const int count)
{
    if constexpr (HasNativeNetgenThreads<Hypothesis>::value)
    {
        hyp->SetNbThreads(count);
        return true;
    }
    else
    {
        (void)hyp;
        (void)count;
        return false;
    }
}

void configureNetgenOptSteps(NETGENPlugin_Hypothesis* hyp, const int fineness)
{
    if (!hyp) return;
    // Keep 2D surface optimization active on VeryCoarse to prevent overlapping surface tris,
    // while skipping heavy global 3D volume smoothing passes on VeryCoarse (NETGEN still removes illegal elements).
    const int surfSteps = (fineness <= NETGENPlugin_Hypothesis::Coarse) ? 1
                        : (fineness == NETGENPlugin_Hypothesis::Moderate) ? 2 : 3;
    const int volSteps = (fineness == NETGENPlugin_Hypothesis::VeryCoarse) ? 0
                       : (fineness == NETGENPlugin_Hypothesis::Coarse) ? 1
                       : (fineness == NETGENPlugin_Hypothesis::Moderate) ? 2 : 3;
    hyp->SetNbSurfOptSteps(surfSteps);
    hyp->SetNbVolOptSteps(volSteps);
}

struct SolidExtentDims {
    double minDim = 0.0;
    double maxDim = 0.0;
};

SolidExtentDims solidBoundingExtents(const TopoDS_Shape& shape)
{
    SolidExtentDims dims;
    if (shape.IsNull())
        return dims;
    Bnd_Box box;
    BRepBndLib::Add(shape, box, false);
    if (box.IsVoid())
        return dims;
    Standard_Real x0 = 0.0, y0 = 0.0, z0 = 0.0, x1 = 0.0, y1 = 0.0, z1 = 0.0;
    box.Get(x0, y0, z0, x1, y1, z1);
    const double dx = std::abs(double(x1 - x0));
    const double dy = std::abs(double(y1 - y0));
    const double dz = std::abs(double(z1 - z0));
    const double minD = std::min({dx, dy, dz});
    const double maxD = std::max({dx, dy, dz});
    if (std::isfinite(minD) && minD > 0.0) dims.minDim = minD;
    if (std::isfinite(maxD) && maxD > 0.0) dims.maxDim = maxD;
    return dims;
}

// Compute a COMSOL-aligned positive lower size bound when automatic min-size (0.0)
// is requested, so SALOME NETGEN's GetDefaultMinSize() never picks tiny partition
// display-triangulation sliver edges and explodes surface triangle counts.
double computeAutoMinSizeFloor(double maxSize, int fineness, double growthRate,
                               double refMinDim, double refMaxDim = 0.0)
{
    if (!std::isfinite(maxSize) || maxSize <= 0.0)
        return 0.0;
    double ratio = 0.05;
    switch (fineness) {
    case NETGENPlugin_Hypothesis::VeryCoarse: ratio = 0.12; break;
    case NETGENPlugin_Hypothesis::Coarse:     ratio = 0.08; break;
    case NETGENPlugin_Hypothesis::Moderate:   ratio = 0.05; break;
    case NETGENPlugin_Hypothesis::Fine:       ratio = 0.025; break;
    case NETGENPlugin_Hypothesis::VeryFine:   ratio = 0.012; break;
    case NETGENPlugin_Hypothesis::UserDefined:
        if (std::isfinite(growthRate) && growthRate > 0.0)
            ratio = std::clamp(growthRate * 0.16, 0.012, 0.12);
        break;
    default: break;
    }
    double hMin = maxSize * ratio;
    const bool isSlender = (refMinDim > 0.0 && refMaxDim > 0.0 && (refMaxDim / refMinDim) >= 4.0);
    if (!isSlender && std::isfinite(refMinDim) && refMinDim > 0.0)
        hMin = std::min(hMin, 0.35 * refMinDim);
    return std::clamp(hMin, maxSize * 0.005, maxSize * 0.25);
}

struct SolidVolumeDelaunayProfile
{
    int faceCount = 0;
    double characteristicThickness = 0.0; // 2 * Volume / SurfaceArea
    double extent = 0.0;
    bool isThinOrComplex = false;
};

SolidVolumeDelaunayProfile analyzeSolidVolumeDelaunayProfile(const TopoDS_Shape& solid)
{
    SolidVolumeDelaunayProfile prof;
    if (solid.IsNull())
        return prof;
    try
    {
        TopTools_IndexedMapOfShape fMap;
        TopExp::MapShapes(solid, TopAbs_FACE, fMap);
        prof.faceCount = fMap.Extent();

        GProp_GProps vProps, sProps;
        BRepGProp::VolumeProperties(solid, vProps);
        BRepGProp::SurfaceProperties(solid, sProps);
        const double vol = std::abs(vProps.Mass());
        const double area = std::abs(sProps.Mass());
        if (std::isfinite(vol) && vol > 0.0 && std::isfinite(area) && area > 1.0e-12)
            prof.characteristicThickness = (2.0 * vol) / area;
        prof.extent = solidBoundingExtents(solid).maxDim;

        const double slenderness = (prof.characteristicThickness > 0.0 && prof.extent > 0.0)
            ? (prof.extent / prof.characteristicThickness) : 0.0;
        const bool veryThinPerforated = (prof.faceCount >= 24 && slenderness >= 12.0);
        const bool ultraComplexPerforated = (prof.faceCount >= 250);
        prof.isThinOrComplex = veryThinPerforated || ultraComplexPerforated;
    }
    catch (...)
    {
    }
    return prof;
}

bool configureDelaunayFriendly3DVolume(NETGENPlugin_Hypothesis* volHyp,
                                      const SolidVolumeDelaunayProfile& prof,
                                      double solidMax,
                                      double solidMin,
                                      int baseFineness,
                                      bool recoveryTighten = false)
{
    if (!volHyp || !prof.isThinOrComplex)
        return false;

    bool changed = false;
    if (volHyp->GetMinSize() > 0.0)
    {
        // volHyp is strictly a 3D-only NETGEN_3D volume hypothesis (surfHyp already enforces
        // surface min size); leaving a large manual MinSize on 3D volume meshing prevents
        // CalcLocalH / advancing-front from adapting down to tiny valid surface triangles.
        volHyp->SetMinSize(0.0);
        changed = true;
    }
    const double targetGrowth = recoveryTighten ? 0.25 : 0.35;
    const double curGrowth = volHyp->GetGrowthRate();
    if (curGrowth > targetGrowth + 0.03 ||
        (volHyp->GetFineness() != NETGENPlugin_Hypothesis::UserDefined &&
         baseFineness <= NETGENPlugin_Hypothesis::Coarse))
    {
        const double nbSegEdge = volHyp->GetNbSegPerEdge();
        const double nbSegRad = volHyp->GetNbSegPerRadius();
        const int surfSteps = volHyp->GetNbSurfOptSteps();
        const int volSteps = volHyp->GetNbVolOptSteps();
        volHyp->SetFineness(NETGENPlugin_Hypothesis::UserDefined);
        volHyp->SetGrowthRate(targetGrowth);
        volHyp->SetNbSegPerEdge(nbSegEdge);
        volHyp->SetNbSegPerRadius(nbSegRad);
        volHyp->SetNbSurfOptSteps(surfSteps);
        volHyp->SetNbVolOptSteps(volSteps);
        changed = true;
    }

    if (std::isfinite(solidMax) && solidMax > 0.0 &&
        prof.characteristicThickness > 0.0 && solidMax > 3.5 * prof.characteristicThickness)
    {
        const double floorRatio = recoveryTighten ? 0.08 : 0.30;
        const double thickMult  = recoveryTighten ? 0.95 : 3.0;
        const double safeFloor = std::max(std::max(0.0, solidMin) * 2.0, solidMax * floorRatio);
        const double matchedMax = std::clamp(prof.characteristicThickness * thickMult, safeFloor, solidMax);
        if (matchedMax < solidMax * 0.98 &&
            (volHyp->GetMaxSize() <= 0.0 || matchedMax < volHyp->GetMaxSize() - 1.0e-6))
        {
            volHyp->SetMaxSize(matchedMax);
            volHyp->SetMinSize(std::min(volHyp->GetMinSize(), matchedMax));
            changed = true;
        }
    }
    return changed;
}

bool triMinSineForQuadSplit(const gp_Vec& a, const gp_Vec& b, const gp_Vec& c, const gp_Vec& refN, double& minSine)
{
    const gp_Vec e01 = b - a;
    const gp_Vec e12 = c - b;
    const gp_Vec e20 = a - c;
    const double l01 = e01.Magnitude();
    const double l12 = e12.Magnitude();
    const double l20 = e20.Magnitude();
    if (l01 <= 1.0e-12 || l12 <= 1.0e-12 || l20 <= 1.0e-12)
        return false;
    const gp_Vec triN = e01.Crossed(c - a);
    const double triArea2 = triN.Magnitude();
    if (triArea2 <= 1.0e-18 || triN.Dot(refN) <= 0.0)
        return false;
    minSine = std::min({
        triArea2 / (l01 * l20),
        triArea2 / (l01 * l12),
        triArea2 / (l12 * l20)
    });
    return true;
}

bool chooseBestQuadSplitDiag13(const gp_Vec p[4], const gp_Vec& refN)
{
    double s13a = -1.0, s13b = -1.0;
    const bool ok13 = triMinSineForQuadSplit(p[0], p[1], p[2], refN, s13a) &&
                      triMinSineForQuadSplit(p[0], p[2], p[3], refN, s13b);
    double s24a = -1.0, s24b = -1.0;
    const bool ok24 = triMinSineForQuadSplit(p[1], p[2], p[3], refN, s24a) &&
                      triMinSineForQuadSplit(p[1], p[3], p[0], refN, s24b);
    const double score13 = ok13 ? std::min(s13a, s13b) : -1.0;
    const double score24 = ok24 ? std::min(s24a, s24b) : -1.0;
    return score13 >= score24;
}

int repairConcaveSweepSourceQuads(SMESH_Mesh* mesh, const TopoDS_Shape& sourceFace,
                                  double minCornerJacThreshold = 0.20)
{
    if (!mesh || sourceFace.IsNull() || sourceFace.ShapeType() != TopAbs_FACE)
        return 0;
    auto* sub = mesh->GetSubMesh(sourceFace);
    if (!sub || !sub->IsMeshComputed())
        return 0;
    auto* subDS = sub->GetSubMeshDS();
    if (!subDS)
        return 0;

    auto nodeVec = [](const SMDS_MeshNode* n) { return gp_Vec(n->X(), n->Y(), n->Z()); };
    const bool isPlanar =
        BRepAdaptor_Surface(TopoDS::Face(sourceFace), false).GetType() == GeomAbs_Plane;

    gp_Vec faceAvgNormal(0.0, 0.0, 0.0);
    if (isPlanar)
    {
        auto it = subDS->GetElements();
        while (it->more())
        {
            const SMDS_MeshElement* elem = it->next();
            if (!elem || elem->GetType() != SMDSAbs_Face) continue;
            const int n = elem->NbCornerNodes();
            if (n < 3) continue;
            const gp_Vec p0 = nodeVec(elem->GetNode(0));
            const gp_Vec p1 = nodeVec(elem->GetNode(1));
            const gp_Vec p2 = nodeVec(elem->GetNode(2));
            faceAvgNormal += (p1 - p0).Crossed(p2 - p0);
        }
    }

    TIDSortedElemSet badDiag13;
    TIDSortedElemSet badDiag24;
    {
        auto it = subDS->GetElements();
        while (it->more())
        {
            const SMDS_MeshElement* elem = it->next();
            if (!elem || elem->GetType() != SMDSAbs_Face || elem->NbCornerNodes() != 4)
                continue;
            const gp_Vec p[4] = {
                nodeVec(elem->GetNode(0)),
                nodeVec(elem->GetNode(1)),
                nodeVec(elem->GetNode(2)),
                nodeVec(elem->GetNode(3))
            };
            gp_Vec c[4];
            gp_Vec sumC(0.0, 0.0, 0.0);
            for (int k = 0; k < 4; ++k)
            {
                c[k] = (p[(k + 1) & 3] - p[k]).Crossed(p[(k + 3) & 3] - p[k]);
                sumC += c[k];
            }
            gp_Vec refN = (isPlanar && faceAvgNormal.Magnitude() > 1.0e-18) ? faceAvgNormal : sumC;
            const double refMag = refN.Magnitude();
            if (refMag <= 1.0e-18)
            {
                badDiag13.insert(elem);
                continue;
            }
            refN /= refMag;

            double minCornerJac = 1.0;
            for (int k = 0; k < 4; ++k)
            {
                const double lNext = (p[(k + 1) & 3] - p[k]).Magnitude();
                const double lPrev = (p[(k + 3) & 3] - p[k]).Magnitude();
                const double denom = lNext * lPrev;
                const double jac = (denom > 1.0e-18) ? (c[k].Dot(refN) / denom) : -1.0;
                minCornerJac = std::min(minCornerJac, jac);
            }
            if (minCornerJac > minCornerJacThreshold)
                continue;

            if (chooseBestQuadSplitDiag13(p, refN))
                badDiag13.insert(elem);
            else
                badDiag24.insert(elem);
        }
    }

    const int repairedCount = static_cast<int>(badDiag13.size() + badDiag24.size());
    if (repairedCount > 0)
    {
        SMESH_MeshEditor editor(mesh);
        if (!badDiag13.empty())
            editor.QuadToTri(badDiag13, true);
        if (!badDiag24.empty())
            editor.QuadToTri(badDiag24, false);
    }
    return repairedCount;
}

double computeHexMinScaledJacobian(const SMDS_MeshElement* hex)
{
    if (!hex || hex->NbCornerNodes() != 8)
        return 1.0;
    const auto& order = SMDS_MeshCell::toVtkOrder(hex->GetVtkType());
    gp_Vec p[8];
    for (int v = 0; v < 8; ++v)
    {
        const SMDS_MeshNode* n = hex->GetNode(order.empty() ? v : order.at(v));
        if (!n) return -1.0;
        p[v] = gp_Vec(n->X(), n->Y(), n->Z());
    }
    auto cornerJac = [](const gp_Vec& a, const gp_Vec& b, const gp_Vec& c) -> double
    {
        const double denom = a.Magnitude() * b.Magnitude() * c.Magnitude();
        if (!(denom > 1.0e-18)) return -1.0;
        return a.Crossed(b).Dot(c) / denom;
    };
    const double j0 = cornerJac(p[1] - p[0], p[3] - p[0], p[4] - p[0]);
    const double j1 = cornerJac(p[2] - p[1], p[0] - p[1], p[5] - p[1]);
    const double j2 = cornerJac(p[3] - p[2], p[1] - p[2], p[6] - p[2]);
    const double j3 = cornerJac(p[0] - p[3], p[2] - p[3], p[7] - p[3]);
    const double j4 = cornerJac(p[7] - p[4], p[5] - p[4], p[0] - p[4]);
    const double j5 = cornerJac(p[4] - p[5], p[6] - p[5], p[1] - p[5]);
    const double j6 = cornerJac(p[5] - p[6], p[7] - p[6], p[2] - p[6]);
    const double j7 = cornerJac(p[6] - p[7], p[4] - p[7], p[3] - p[7]);
    const gp_Vec e1 = (p[1] - p[0]) + (p[2] - p[3]) + (p[5] - p[4]) + (p[6] - p[7]);
    const gp_Vec e2 = (p[3] - p[0]) + (p[2] - p[1]) + (p[7] - p[4]) + (p[6] - p[5]);
    const gp_Vec e3 = (p[4] - p[0]) + (p[5] - p[1]) + (p[6] - p[2]) + (p[7] - p[3]);
    const double jc = cornerJac(e1, e2, e3);
    return std::min({j0, j1, j2, j3, j4, j5, j6, j7, jc});
}

int repairNegativeJacobianSweepHexColumns(SMESH_Mesh* mesh,
                                          const TopoDS_Shape& solid,
                                          const TopoDS_Shape& sourceFace,
                                          int layers)
{
    if (!mesh || solid.IsNull() || sourceFace.IsNull())
        return 0;
    auto* solidSub = mesh->GetSubMesh(solid);
    auto* sourceSub = mesh->GetSubMesh(sourceFace);
    if (!solidSub || !sourceSub || !solidSub->IsMeshComputed() || !sourceSub->IsMeshComputed())
        return 0;
    auto* solidDS = solidSub->GetSubMeshDS();
    auto* sourceDS = sourceSub->GetSubMeshDS();
    if (!solidDS || !sourceDS)
        return 0;

    std::vector<const SMDS_MeshElement*> badHexes;
    {
        auto it = solidDS->GetElements();
        while (it->more())
        {
            const SMDS_MeshElement* elem = it->next();
            if (!elem || elem->GetType() != SMDSAbs_Volume || elem->NbCornerNodes() != 8)
                continue;
            const double jac = computeHexMinScaledJacobian(elem);
            if (!std::isfinite(jac) || jac <= 1.0e-6)
                badHexes.push_back(elem);
        }
    }
    if (badHexes.empty())
        return 0;

    using QuadKey = std::array<smIdType, 4>;
    auto makeQuadKey = [](smIdType a, smIdType b, smIdType c, smIdType d) -> QuadKey
    {
        QuadKey k{a, b, c, d};
        std::sort(k.begin(), k.end());
        return k;
    };

    std::map<QuadKey, const SMDS_MeshElement*> sourceQuadByNodes;
    {
        auto it = sourceDS->GetElements();
        while (it->more())
        {
            const SMDS_MeshElement* f = it->next();
            if (!f || f->GetType() != SMDSAbs_Face || f->NbCornerNodes() != 4)
                continue;
            const QuadKey k = makeQuadKey(f->GetNode(0)->GetID(), f->GetNode(1)->GetID(),
                                          f->GetNode(2)->GetID(), f->GetNode(3)->GetID());
            sourceQuadByNodes[k] = f;
        }
    }
    if (sourceQuadByNodes.empty())
        return 0;

    static constexpr int kHexFaces[6][4] = {
        {0, 1, 2, 3}, {4, 5, 6, 7},
        {0, 1, 5, 4}, {1, 2, 6, 5},
        {2, 3, 7, 6}, {3, 0, 4, 7}
    };
    static constexpr int kOppositeFace[6] = {1, 0, 4, 5, 2, 3};
    const auto& hexOrder = SMDS_MeshCell::toVtkOrder(VTK_HEXAHEDRON);

    auto hexFaceKey = [&](const SMDS_MeshElement* hex, int fi) -> QuadKey
    {
        smIdType ids[4];
        for (int k = 0; k < 4; ++k)
        {
            const int v = kHexFaces[fi][k];
            ids[k] = hex->GetNode(hexOrder.empty() ? v : hexOrder.at(v))->GetID();
        }
        return makeQuadKey(ids[0], ids[1], ids[2], ids[3]);
    };

    std::map<QuadKey, std::vector<const SMDS_MeshElement*>> hexByQuadFace;
    {
        auto it = solidDS->GetElements();
        while (it->more())
        {
            const SMDS_MeshElement* elem = it->next();
            if (!elem || elem->GetType() != SMDSAbs_Volume || elem->NbCornerNodes() != 8)
                continue;
            for (int fi = 0; fi < 6; ++fi)
                hexByQuadFace[hexFaceKey(elem, fi)].push_back(elem);
        }
    }

    const int maxHops = std::max(layers + 2, 8);
    std::set<const SMDS_MeshElement*> offendingSourceQuads;
    for (const SMDS_MeshElement* bad : badHexes)
    {
        bool found = false;
        for (int startFace = 0; startFace < 6 && !found; ++startFace)
        {
            const SMDS_MeshElement* curHex = bad;
            int curOutFace = startFace;
            for (int hop = 0; hop <= maxHops; ++hop)
            {
                const QuadKey fk = hexFaceKey(curHex, curOutFace);
                const auto srcIt = sourceQuadByNodes.find(fk);
                if (srcIt != sourceQuadByNodes.end())
                {
                    offendingSourceQuads.insert(srcIt->second);
                    found = true;
                    break;
                }
                const auto adjIt = hexByQuadFace.find(fk);
                if (adjIt == hexByQuadFace.end() || adjIt->second.size() != 2)
                    break;
                const SMDS_MeshElement* nextHex =
                    (adjIt->second[0] == curHex) ? adjIt->second[1] : adjIt->second[0];
                if (!nextHex)
                    break;
                int enteredFace = -1;
                for (int nfi = 0; nfi < 6; ++nfi)
                {
                    if (hexFaceKey(nextHex, nfi) == fk)
                    {
                        enteredFace = nfi;
                        break;
                    }
                }
                if (enteredFace < 0)
                    break;
                curHex = nextHex;
                curOutFace = kOppositeFace[enteredFace];
            }
        }
    }

    if (offendingSourceQuads.empty())
        return 0;

    auto nodeVec = [](const SMDS_MeshNode* n) { return gp_Vec(n->X(), n->Y(), n->Z()); };
    TIDSortedElemSet splitDiag13;
    TIDSortedElemSet splitDiag24;
    for (const SMDS_MeshElement* q : offendingSourceQuads)
    {
        const gp_Vec p[4] = {
            nodeVec(q->GetNode(0)), nodeVec(q->GetNode(1)),
            nodeVec(q->GetNode(2)), nodeVec(q->GetNode(3))
        };
        gp_Vec refN(0.0, 0.0, 0.0);
        for (int k = 0; k < 4; ++k)
            refN += (p[(k + 1) & 3] - p[k]).Crossed(p[(k + 3) & 3] - p[k]);
        const double mag = refN.Magnitude();
        if (mag <= 1.0e-18)
        {
            splitDiag13.insert(q);
            continue;
        }
        refN /= mag;
        if (chooseBestQuadSplitDiag13(p, refN))
            splitDiag13.insert(q);
        else
            splitDiag24.insert(q);
    }

    SMESH_MeshEditor editor(mesh);
    if (!splitDiag13.empty())
        editor.QuadToTri(splitDiag13, true);
    if (!splitDiag24.empty())
        editor.QuadToTri(splitDiag24, false);
    return static_cast<int>(offendingSourceQuads.size());
}

static bool classifySweepNonCapEdges(
    const TopoDS_Shape& solid,
    const TopoDS_Shape& source,
    const TopoDS_Shape& target,
    const std::map<int, int>& explicitEdgeDivs,
    const SMESHDS_Mesh* ds,
    int totalLayers,
    std::vector<std::pair<TopoDS_Shape, int>>& outEdgeDivs)
{
    outEdgeDivs.clear();
    if (solid.IsNull() || source.IsNull() || target.IsNull() || !ds || totalLayers < 1)
        return false;

    TopTools_IndexedMapOfShape sourceVerts, targetVerts, caps, allEdges, solidVerts;
    TopExp::MapShapes(source, TopAbs_VERTEX, sourceVerts);
    TopExp::MapShapes(target, TopAbs_VERTEX, targetVerts);
    TopExp::MapShapes(source, TopAbs_EDGE, caps);
    TopExp::MapShapes(target, TopAbs_EDGE, caps);
    TopExp::MapShapes(solid, TopAbs_EDGE, allEdges);

    for (int i = 1; i <= sourceVerts.Extent(); ++i)
    {
        if (targetVerts.Contains(sourceVerts(i)))
            return false;
    }

    struct NonCapEdge
    {
        TopoDS_Edge edge;
        int shapeId = 0;
        int va = 0;
        int vb = 0;
        double len = 0.0;
        gp_Vec dirAtA;
        gp_Vec dirAtB;
        bool validTangent = false;
    };
    std::vector<NonCapEdge> nonCapEdges;
    std::map<int, std::vector<int>> vertToEdges;

    auto edgeTangents = [](const TopoDS_Edge& edge, gp_Vec& dirAtFirst, gp_Vec& dirAtLast) -> bool {
        try
        {
            BRepAdaptor_Curve curve(edge);
            const double u0 = curve.FirstParameter();
            const double u1 = curve.LastParameter();
            gp_Pnt p;
            gp_Vec d1a, d1b;
            curve.D1(u0, p, d1a);
            curve.D1(u1, p, d1b);
            if (d1a.Magnitude() < 1.0e-12 || d1b.Magnitude() < 1.0e-12)
                return false;
            if (edge.Orientation() == TopAbs_REVERSED)
            {
                dirAtFirst = -d1b.Normalized();
                dirAtLast = -d1a.Normalized();
            }
            else
            {
                dirAtFirst = d1a.Normalized();
                dirAtLast = d1b.Normalized();
            }
            return true;
        }
        catch (...)
        {
            return false;
        }
    };

    for (int i = 1; i <= allEdges.Extent(); ++i)
    {
        if (caps.Contains(allEdges(i))) continue;
        const TopoDS_Edge edge = TopoDS::Edge(allEdges(i));
        if (BRep_Tool::Degenerated(edge)) continue;
        TopoDS_Vertex vFirst, vLast;
        TopExp::Vertices(edge, vFirst, vLast, true);
        if (vFirst.IsNull() || vLast.IsNull() || vFirst.IsSame(vLast))
            return false;
        const int va = solidVerts.Add(vFirst);
        const int vb = solidVerts.Add(vLast);
        NonCapEdge item;
        item.edge = edge;
        item.shapeId = ds->ShapeToIndex(edge);
        item.va = va;
        item.vb = vb;
        GProp_GProps props;
        BRepGProp::LinearProperties(edge, props);
        item.len = std::max(1.0e-9, std::abs(props.Mass()));
        item.validTangent = edgeTangents(edge, item.dirAtA, item.dirAtB);
        if (!item.validTangent)
        {
            const gp_Vec chord(BRep_Tool::Pnt(vFirst), BRep_Tool::Pnt(vLast));
            if (chord.Magnitude() > 1.0e-12)
            {
                item.dirAtA = chord.Normalized();
                item.dirAtB = item.dirAtA;
                item.validTangent = true;
            }
        }
        const int idx = int(nonCapEdges.size());
        nonCapEdges.push_back(std::move(item));
        vertToEdges[va].push_back(idx);
        vertToEdges[vb].push_back(idx);
    }

    if (nonCapEdges.empty())
        return false;

    std::vector<bool> visited(nonCapEdges.size(), false);
    std::vector<std::vector<int>> chains;

    for (int ei = 0; ei < int(nonCapEdges.size()); ++ei)
    {
        const auto& start = nonCapEdges[std::size_t(ei)];
        const bool aIsSrc = sourceVerts.Contains(solidVerts(start.va));
        const bool bIsSrc = sourceVerts.Contains(solidVerts(start.vb));
        if (aIsSrc == bIsSrc || visited[std::size_t(ei)]) continue;

        std::vector<int> chain;
        int prevEdge = ei;
        int curV = aIsSrc ? start.va : start.vb;
        int nextV = aIsSrc ? start.vb : start.va;
        visited[std::size_t(ei)] = true;
        chain.push_back(ei);

        int guard = 0;
        while (!targetVerts.Contains(solidVerts(nextV)) && guard++ <= int(nonCapEdges.size()))
        {
            if (sourceVerts.Contains(solidVerts(nextV)))
                return false;
            const auto& pe = nonCapEdges[std::size_t(prevEdge)];
            const gp_Vec incomingDir = (nextV == pe.vb) ? pe.dirAtB : -pe.dirAtA;
            int bestNext = -1;
            double bestDot = 0.75;
            const auto adjIt = vertToEdges.find(nextV);
            if (adjIt == vertToEdges.end())
                return false;
            for (int cand : adjIt->second)
            {
                if (visited[std::size_t(cand)]) continue;
                const auto& ce = nonCapEdges[std::size_t(cand)];
                const gp_Vec outDir = (ce.va == nextV) ? ce.dirAtA : -ce.dirAtB;
                if (!pe.validTangent || !ce.validTangent) continue;
                const double dot = incomingDir.Dot(outDir);
                if (dot > bestDot)
                {
                    bestDot = dot;
                    bestNext = cand;
                }
            }
            if (bestNext < 0)
                return false;
            visited[std::size_t(bestNext)] = true;
            chain.push_back(bestNext);
            curV = nextV;
            const auto& picked = nonCapEdges[std::size_t(bestNext)];
            nextV = (picked.va == curV) ? picked.vb : picked.va;
            prevEdge = bestNext;
        }
        if (!targetVerts.Contains(solidVerts(nextV)))
            return false;
        chains.push_back(std::move(chain));
    }

    for (std::size_t ei = 0; ei < nonCapEdges.size(); ++ei)
    {
        if (visited[ei]) continue;
        const auto& e = nonCapEdges[ei];
        if (sourceVerts.Contains(solidVerts(e.va)) || targetVerts.Contains(solidVerts(e.va)) ||
            sourceVerts.Contains(solidVerts(e.vb)) || targetVerts.Contains(solidVerts(e.vb)))
        {
            return false;
        }
    }

    if (chains.empty())
        return false;

    for (const auto& chain : chains)
    {
        const int k = int(chain.size());
        if (totalLayers < k)
            return false;
        if (k == 1)
        {
            outEdgeDivs.emplace_back(nonCapEdges[std::size_t(chain[0])].edge, totalLayers);
            continue;
        }
        std::vector<int> segs(std::size_t(k), 0);
        int fixedSum = 0;
        std::vector<int> freePos;
        for (int ci = 0; ci < k; ++ci)
        {
            const int sid = nonCapEdges[std::size_t(chain[std::size_t(ci)])].shapeId;
            const auto it = (sid > 0) ? explicitEdgeDivs.find(sid) : explicitEdgeDivs.end();
            if (it != explicitEdgeDivs.end() && it->second > 0)
            {
                segs[std::size_t(ci)] = it->second;
                fixedSum += it->second;
            }
            else
            {
                freePos.push_back(ci);
            }
        }
        if (freePos.empty())
        {
            if (fixedSum != totalLayers)
                return false;
        }
        else
        {
            const int remTotal = totalLayers - fixedSum;
            if (remTotal < int(freePos.size()))
                return false;
            double sumLen = 0.0;
            for (int pos : freePos)
                sumLen += nonCapEdges[std::size_t(chain[std::size_t(pos)])].len;
            struct Rem { double frac; int pos; };
            std::vector<Rem> remainders;
            remainders.reserve(freePos.size());
            int assigned = 0;
            const int budget = remTotal - int(freePos.size());
            for (int pos : freePos)
            {
                const double len = nonCapEdges[std::size_t(chain[std::size_t(pos)])].len;
                const double exact = double(budget) * (len / std::max(1.0e-12, sumLen));
                const int fl = int(std::floor(exact));
                segs[std::size_t(pos)] = 1 + fl;
                assigned += fl;
                remainders.push_back({exact - fl, pos});
            }
            std::sort(remainders.begin(), remainders.end(), [](const Rem& a, const Rem& b) {
                return a.frac > b.frac;
            });
            for (int r = 0; r < budget - assigned && r < int(remainders.size()); ++r)
                ++segs[std::size_t(remainders[std::size_t(r)].pos)];
        }
        for (int ci = 0; ci < k; ++ci)
            outEdgeDivs.emplace_back(nonCapEdges[std::size_t(chain[std::size_t(ci)])].edge, segs[std::size_t(ci)]);
    }
    return true;
}

class ComputeLock
{
public:
    ComputeLock()
    {
#ifdef _WIN32
        AcquireSRWLockExclusive(&mutex());
#else
        mutex().lock();
#endif
    }
    ~ComputeLock()
    {
#ifdef _WIN32
        ReleaseSRWLockExclusive(&mutex());
#else
        mutex().unlock();
#endif
    }
    ComputeLock(const ComputeLock&) = delete;
    ComputeLock& operator=(const ComputeLock&) = delete;
private:
#ifdef _WIN32
    static SRWLOCK& mutex()
    {
        static SRWLOCK value = SRWLOCK_INIT;
        return value;
    }
#else
    static std::mutex& mutex()
    {
        static std::mutex value;
        return value;
    }
#endif
};

template <class T>
T* makeHypothesisCompat(SMESH_Gen* gen)
{
    const int id = gen->GetANewId();
    if constexpr (std::is_constructible_v<T, int, SMESH_Gen*>)
        return new T(id, gen);
    else
        return new T(id, 0, gen);
}

void setError(char* buffer, std::size_t capacity, const std::string& message)
{
    if (!buffer || capacity == 0) return;
    const std::size_t count = std::min(capacity - 1, message.size());
    std::memcpy(buffer, message.data(), count);
    buffer[count] = '\0';
}

std::filesystem::path utf8Path(const char* value)
{
    if (!value || !*value) return {};
#ifdef _WIN32
    return std::filesystem::u8path(value);
#else
    return std::filesystem::path(value);
#endif
}

TopoDS_Shape indexedShape(const TopoDS_Shape& root, TopAbs_ShapeEnum type,
                          int shapeIndex, const char* label)
{
    if (shapeIndex <= 0)
        throw std::runtime_error(std::string("Missing topology index for ") + label);
    TopTools_IndexedMapOfShape shapes;
    TopExp::MapShapes(root, type, shapes);
    if (shapeIndex > shapes.Extent())
        throw std::runtime_error(std::string("Invalid BREP topology index for ") + label);
    return shapes(shapeIndex);
}

void requireHypothesis(SMESH_Mesh& mesh,
                       const TopoDS_Shape& shape,
                       SMESH_Hypothesis& hypothesis,
                       const char* label)
{
    std::string detail;
    const auto status = mesh.AddHypothesis(shape, hypothesis.GetID(), &detail);
    if (SMESH_Hypothesis::IsStatusFatal(status))
    {
        std::ostringstream message;
        message << "SMESH rejected " << label << " (status=" << int(status) << ')';
        if (!detail.empty()) message << ": " << detail;
        throw std::runtime_error(message.str());
    }
}

bool belongsTo(const TopoDS_Shape& edge, const TopTools_IndexedMapOfShape& edges)
{
    return edges.Contains(edge);
}
