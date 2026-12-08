#pragma once

// Internal module included by SMESHBridge.cpp inside its anonymous namespace.
// Encapsulates content-addressed BREP fingerprinting/caching, persistent conformal
// & NETGEN sessions, progress listeners, and tracked .msz lifecycle management.

// Compute a path-independent 128-bit FNV-1a content fingerprint + byte size so
// identical BREP geometry exported into distinct temporary UI job directories
// resolves to the exact same cache/session key, memoized by (path, size, mtime).
static std::string brepFileContentKey(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || !size) throw std::runtime_error("Cannot stat BREP geometry");
    const auto modified = std::filesystem::last_write_time(path, ec);
    if (ec) throw std::runtime_error("Cannot stat BREP modification time");
    const long long mtimeTicks = static_cast<long long>(modified.time_since_epoch().count());
    const auto norm = std::filesystem::weakly_canonical(path, ec);
    const std::string normPath = (ec ? path : norm).u8string();

    struct StatMemoEntry { std::string path; std::uintmax_t size = 0; long long mtime = 0; std::string key; };
    static std::mutex s_memoMutex;
    static std::vector<StatMemoEntry> s_memo;
    {
        const std::lock_guard<std::mutex> lock(s_memoMutex);
        for (const auto& entry : s_memo)
        {
            if (entry.path == normPath && entry.size == size && entry.mtime == mtimeTicks)
                return entry.key;
        }
    }

    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open BREP geometry for content digest");
    std::uint64_t h1 = 14695981039346656037ULL;
    std::uint64_t h2 = 1099511628211ULL ^ 0x9e3779b97f4a7c15ULL;
    char buf[65536];
    while (in.good())
    {
        in.read(buf, sizeof(buf));
        const std::streamsize n = in.gcount();
        for (std::streamsize i = 0; i < n; ++i)
        {
            const unsigned char b = static_cast<unsigned char>(buf[i]);
            h1 ^= b;
            h1 *= 1099511628211ULL;
            h2 ^= static_cast<std::uint64_t>(b) + 0x517cc1b727220a95ULL;
            h2 *= 1099511628211ULL;
        }
    }
    if (!in.eof() && in.fail())
        throw std::runtime_error("Failed reading BREP geometry for content digest");

    std::ostringstream oss;
    oss << "brep128:" << size << ':' << std::hex << std::setfill('0')
        << std::setw(16) << h1 << std::setw(16) << h2;
    const std::string key = oss.str();

    {
        const std::lock_guard<std::mutex> lock(s_memoMutex);
        if (s_memo.size() >= 32)
            s_memo.erase(s_memo.begin());
        s_memo.push_back({normPath, size, mtimeTicks, key});
    }
    return key;
}

static std::string brepFileGeneration(const std::filesystem::path& path)
{
    return brepFileContentKey(path);
}

TopoDS_Shape readCachedBridgeBrepShape(const std::filesystem::path& path)
{
    if (path.empty())
        throw std::runtime_error("Empty BREP path");
    std::error_code ec;
    const auto normalized = std::filesystem::weakly_canonical(path, ec);
    const std::string keyPath = (ec ? path : normalized).u8string();
    const auto fileSize = std::filesystem::file_size(path, ec);
    const auto mtime = std::filesystem::last_write_time(path, ec);
    const long long mtimeTicks = ec ? 0LL : static_cast<long long>(mtime.time_since_epoch().count());
    const std::string contentKey = (!ec && fileSize > 0) ? brepFileContentKey(path) : std::string{};

    static std::mutex cacheMutex;
    static std::string cachedKeyPath;
    static std::uintmax_t cachedFileSize = 0;
    static long long cachedMtimeTicks = 0;
    static std::string cachedContentKey;
    static TopoDS_Shape cachedShape;

    if (!ec && fileSize > 0)
    {
        const std::lock_guard<std::mutex> lock(cacheMutex);
        if (!cachedShape.IsNull() &&
            ((cachedKeyPath == keyPath && cachedFileSize == fileSize && cachedMtimeTicks == mtimeTicks) ||
             (!contentKey.empty() && cachedContentKey == contentKey)))
        {
            return cachedShape;
        }
    }

    std::ifstream input(path, std::ios::binary);
    if (!input)
        throw std::runtime_error("Cannot open BREP geometry");
    TopoDS_Shape shape;
    BRep_Builder builder;
    BRepTools::Read(shape, input, builder);
    if (!shape.IsNull() && !ec && fileSize > 0)
    {
        const std::lock_guard<std::mutex> lock(cacheMutex);
        cachedKeyPath = keyPath;
        cachedFileSize = fileSize;
        cachedMtimeTicks = mtimeTicks;
        cachedContentKey = contentKey;
        cachedShape = shape;
    }
    return shape;
}

// Read-only observer of native completion events. It neither forwards events
// nor requests Compute, and does not alter hypotheses or dependency traversal.
class NativeDomainProgress final : public SMESH_subMeshEventListener
{
public:
    explicit NativeDomainProgress(std::function<void()> complete)
        : SMESH_subMeshEventListener(false, "CAE_NativeDomainProgress"), complete_(std::move(complete)) {}
    void deactivate() { active_ = false; complete_ = {}; }
    void ProcessEvent(int, int eventType, SMESH_subMesh* sub,
        SMESH_subMeshEventListenerData*, const SMESH_Hypothesis*) override
    {
        if (!active_ || eventType != SMESH_subMesh::COMPUTE_EVENT)
            return;
        if (g_netgenCancelRequested.load(std::memory_order_acquire)) {
            try { cancelActiveNetgenAlgorithms(); } catch (...) {}
            return;
        }
        if (reported_ || !sub ||
            sub->GetComputeState() != SMESH_subMesh::COMPUTE_OK || !sub->IsMeshComputed()) return;
        reported_ = true;
        try { if (complete_) complete_(); } catch (...) { /* presentation must not fail Compute */ }
    }
private:
    std::function<void()> complete_;
    bool reported_ = false;
    bool active_ = true;
};

std::string computeError(SMESH_Mesh& mesh, const TopoDS_Shape& shape)
{
    std::ostringstream out;
    int count = 0;
    auto it = mesh.GetSubMesh(shape)->getDependsOnIterator(true, false);
    while (it->more())
    {
        SMESH_subMesh* sub = it->next();
        auto err = sub->GetComputeError();
        if (err && !err->IsOK())
        {
            out << " [shape=" << sub->GetId() << ": " << err->myComment << ']';
            if (++count >= 8) { out << " (additional submesh errors omitted)"; break; }
        }
    }
    if (!count)
        out << " [shape=" << mesh.GetSubMesh(shape)->GetId()
            << ", algoState=" << int(mesh.GetSubMesh(shape)->GetAlgoState())
            << ", computeState=" << int(mesh.GetSubMesh(shape)->GetComputeState()) << ']';
    return out.str();
}

// Persistent parent SMESH_Mesh for conformal hybrid (MappedHex/Prism3D/NETGEN) workflows.
// Only hypotheses and geometry belonging to dirty Tet domains are cleared on re-runs
// where topology and sweep parameters match, keeping untouched Sweep/Tet domains intact.
struct NativeConformalSession
{
    std::string topologyKey;
    TopoDS_Shape imported;
    TopoDS_Shape meshShape;
    std::vector<TopoDS_Shape> solids;
    TopTools_IndexedMapOfShape faces;
    std::map<int, std::vector<int>> owners;
    std::set<int> included;
    std::set<int> sweepOriginals;
    std::map<int, int> regions;
    std::map<int, std::pair<int, std::string>> solidInfoByShapeId;
    std::map<int, std::string> faceRoleByFaceId;
    std::map<int, double> sweepCharSizes;
    std::vector<int> keptSweepPriorityIds;
    std::vector<std::pair<int, int>> uiFaceMap;
    // Destroy mesh only after hypotheses clean up Quadrangle_2D proxies, and before clearing hypotheses/listeners.
    std::vector<std::unique_ptr<NativeDomainProgress>> nativeProgress;
    std::vector<std::unique_ptr<SMESH_Hypothesis>> hypotheses;
    std::unique_ptr<SMESH_Mesh> mesh;
    std::map<int, std::string> tetSolidOwnConfigs;
    std::map<int, std::string> tetSolidMszKeys;
    std::map<int, std::filesystem::path> activeMszFiles;
    std::map<int, NETGENPlugin_Hypothesis_2D*> tetSurfHyps;
    std::map<int, NETGENPlugin_Hypothesis*> tetVolHyps;
    std::map<int, double> tetSizes;

    void replaceMszFile(int solidOrig, const std::filesystem::path& newPath)
    {
        std::error_code ec;
        const auto it = activeMszFiles.find(solidOrig);
        if (it != activeMszFiles.end())
        {
            if (it->second != newPath && !it->second.empty())
                std::filesystem::remove(it->second, ec);
            if (newPath.empty())
                activeMszFiles.erase(it);
            else
                it->second = newPath;
        }
        else if (!newPath.empty())
        {
            activeMszFiles.emplace(solidOrig, newPath);
        }
    }

    ~NativeConformalSession()
    {
        if (mesh && !meshShape.IsNull())
        {
            for (const auto& h : hypotheses)
            {
                if (auto* q2d = dynamic_cast<StdMeshers_Quadrangle_2D*>(h.get()))
                {
                    try
                    {
                        SMESH_Hypothesis::Hypothesis_Status st = SMESH_Hypothesis::HYP_OK;
                        q2d->StdMeshers_Quadrangle_2D::CheckHypothesis(*mesh, meshShape, st);
                    }
                    catch (...) {}
                }
            }
        }
        mesh.reset();
        hypotheses.clear();
        std::error_code ec;
        for (const auto& kv : activeMszFiles)
        {
            if (!kv.second.empty())
                std::filesystem::remove(kv.second, ec);
        }
        activeMszFiles.clear();
    }
};

static std::unique_ptr<NativeConformalSession> g_nativeConformalSession;

// A live parent Mesh shared by successive scoped NETGEN Tet operations.
// All access is serialized by ComputeLock. Unlike merging exported VTK files,
// this preserves native shared Face/Edge submeshes and their node identities.
struct NativeTetSession
{
    std::string key;
    std::string geometryKey; // CAD content, parent scope and OCC mode, excluding sizing.
    TopoDS_Shape inputShape;
    TopoDS_Shape mainShape;
    TopTools_IndexedMapOfShape solids;
    // Mesh must be destroyed before hypotheses and progress listeners.
    std::vector<std::unique_ptr<NativeDomainProgress>> nativeProgress;
    std::vector<std::unique_ptr<SMESH_Hypothesis>> hypotheses;
    std::unique_ptr<SMESH_Mesh> mesh;
    std::map<int, std::string> solidConfiguration;
    std::map<int, TopoDS_Shape> surfaceScopes;
    std::map<int, std::string> faceConfiguration;
    bool surfaceAlgorithmInstalled = false;
    bool volumeAlgorithmInstalled = false;
    std::map<int,std::vector<TopoDS_Shape>> faceImages;
    std::map<int,std::vector<TopoDS_Shape>> edgeImages;
    std::map<int, std::string> edgeConfiguration;
    std::set<int> completed;
    std::vector<std::filesystem::path> activeMszFiles;

    ~NativeTetSession()
    {
        mesh.reset();
        hypotheses.clear();
        std::error_code ec;
        for (const auto& p : activeMszFiles)
        {
            if (!p.empty())
                std::filesystem::remove(p, ec);
        }
        activeMszFiles.clear();
    }
};

static std::unique_ptr<NativeTetSession> g_nativeTetSession;

struct NativeCadPreparation
{
    std::string key;
    TopoDS_Shape inputShape;
    TopoDS_Shape mainShape;
    TopTools_IndexedMapOfShape solids;
    std::map<int,std::vector<TopoDS_Shape>> faceImages;
    std::map<int,std::vector<TopoDS_Shape>> edgeImages;
};
// Root remeshing changes hypotheses, not geometry. Keep one verified native
// OCC preparation independently of the disposable SMESH_Mesh session.
static std::unique_ptr<NativeCadPreparation> g_nativeCadPreparation;
