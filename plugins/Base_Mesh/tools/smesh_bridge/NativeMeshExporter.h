#pragma once

// Internal module included by SMESHBridge.cpp inside its anonymous namespace.
// Encapsulates SMESH -> VTK legacy (ASCII/binary) & BodyFitting export, boundary metadata,
// singleton generator lookup, and element counting.

template<class PointIndex>
void cadBoundaryMetadata(const SMESH_Mesh& mesh, const PointIndex& pointIds,
                         vtkIdTypeArray* connectivity, vtkDoubleArray* descriptors)
{
    connectivity->SetName("CadBoundaryConnectivity");
    descriptors->SetName("CadBoundaryDescriptors");
    descriptors->SetNumberOfComponents(6);
    TopTools_IndexedMapOfShape faces;
    TopExp::MapShapes(mesh.GetShapeToMesh(), TopAbs_FACE, faces);
    const auto* data = mesh.GetMeshDS();
    for (int i = 1; i <= faces.Extent(); ++i) {
        const int shapeId = data->ShapeToIndex(faces(i));
        const double row[]{double(shapeId), 0.0, 0.0, 0.0, 0.0, double(i)};
        descriptors->InsertNextTuple(row);
    }
    auto iterator = data->facesIterator();
    while (iterator->more()) {
        const auto* face = iterator->next();
        if (!face || face->GetShapeID() <= 0 || face->NbNodes() < 3) continue;
        std::vector<vtkIdType> nodes;
        for (int n = 0; n < face->NbNodes(); ++n) {
            const auto found = pointIds.find(face->GetNode(n));
            if (found == pointIds.end()) break;
            nodes.push_back(vtkIdType(found->second));
        }
        if (nodes.size() != std::size_t(face->NbNodes())) continue;
        connectivity->InsertNextValue(face->GetShapeID());
        connectivity->InsertNextValue(vtkIdType(nodes.size()));
        for (auto id : nodes) connectivity->InsertNextValue(id);
    }
}

template<class PointIndex>
vtkSmartPointer<vtkIntArray> caeBoundaryFacets(const SMESH_Mesh& mesh, const PointIndex& pointIds, int dimension)
{
    auto facets = vtkSmartPointer<vtkIntArray>::New();
    facets->SetName("SmeshBoundaryFacets"); facets->SetNumberOfComponents(23);
    auto append = [&](const SMDS_MeshElement* element, int dim, int region) {
        if (!element || region <= 0 || element->NbNodes() > 20) return;
        int row[23]; std::fill(std::begin(row), std::end(row), -1);
        row[0] = dim; row[1] = region; row[2] = element->NbNodes();
        for (int n = 0; n < element->NbNodes(); ++n) {
            auto found = pointIds.find(element->GetNode(n)); if (found == pointIds.end()) return;
            row[n+3] = int(found->second);
        }
        facets->InsertNextTypedTuple(row);
    };
    const auto* data = mesh.GetMeshDS();
    for (int dim = 0; dim < dimension; ++dim) {
        TopTools_IndexedMapOfShape shapes;
        TopExp::MapShapes(mesh.GetShapeToMesh(), dim == 0 ? TopAbs_VERTEX : dim == 1 ? TopAbs_EDGE : TopAbs_FACE, shapes);
        std::map<int, int> indices;
        for (int i = 1; i <= shapes.Extent(); ++i) indices[data->ShapeToIndex(shapes(i))] = i;
        if (dim == 0) {
            auto it = data->nodesIterator();
            while (it->more()) {
                const auto* node = it->next(); const auto found = indices.find(node->GetShapeID());
                if (found == indices.end()) continue;
                const auto id = pointIds.find(node); if (id == pointIds.end()) continue;
                int row[23]; std::fill(std::begin(row), std::end(row), -1);
                row[0]=0; row[1]=found->second; row[2]=1; row[3]=int(id->second); facets->InsertNextTypedTuple(row);
            }
        } else if (dim == 1) {
            auto it = data->edgesIterator(); while (it->more()) { const auto* e=it->next(); append(e, dim, indices[e->GetShapeID()]); }
        } else {
            auto it = data->facesIterator(); while (it->more()) { const auto* e=it->next(); append(e, dim, indices[e->GetShapeID()]); }
        }
    }
    return facets;
}

template <typename NodeMap>
std::vector<vtkIdType> resolveVtkCellNodeIds(const SMDS_MeshElement* cell, const NodeMap& nodeMap)
{
    const int count = cell->NbNodes();
    SMDS_VolumeTool tool(cell, /*ignoreCentralNodes=*/true);
    const bool useOriented = !cell->IsQuadratic() &&
                             tool.GetVolumeType() != SMDS_VolumeTool::UNKNOWN &&
                             tool.NbNodes() == count;
    if (useOriented && !tool.IsForward())
        tool.Inverse();
    const SMDS_MeshNode** orientedNodes = useOriented ? tool.GetNodes() : nullptr;
    const auto& vtkOrder = SMDS_MeshCell::toVtkOrder(cell->GetVtkType());
    const bool isLinearWedge = (static_cast<int>(cell->GetVtkType()) == VTK_WEDGE && count == 6);
    static constexpr int kWedgeInwardOrder[6] = {0, 2, 1, 3, 5, 4};
    std::vector<vtkIdType> ids(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i)
    {
        const int orderIndex = isLinearWedge ? kWedgeInwardOrder[i] : i;
        const int smdsIndex = vtkOrder.empty() ? orderIndex : vtkOrder.at(orderIndex);
        const SMDS_MeshNode* node = orientedNodes ? orientedNodes[smdsIndex] : cell->GetNode(smdsIndex);
        const auto found = nodeMap.find(node);
        if (found == nodeMap.end()) throw std::runtime_error("Invalid SMESH cell connectivity");
        ids[static_cast<std::size_t>(i)] = static_cast<vtkIdType>(found->second);
    }
    return ids;
}

// Legacy VTK requires big-endian binary values on all host architectures.
class BinaryVtkBuffer
{
public:
    explicit BinaryVtkBuffer(std::ofstream& output) : out_(output) {}
    ~BinaryVtkBuffer() { flush(); }

    void int32(std::int32_t value) { appendBigEndian(value); }
    void float64(double value) { appendBigEndian(value); }
    void flush()
    {
        if (size_)
        {
            out_.write(buffer_.data(), static_cast<std::streamsize>(size_));
            size_ = 0;
        }
    }
private:
    template<typename T> void appendBigEndian(T value)
    {
        unsigned char bytes[sizeof(T)];
        std::memcpy(bytes, &value, sizeof(T));
        const std::uint16_t one = 1;
        if (*reinterpret_cast<const unsigned char*>(&one))
            std::reverse(bytes, bytes + sizeof(T));
        if (size_ + sizeof(T) > buffer_.size()) flush();
        std::memcpy(buffer_.data() + size_, bytes, sizeof(T));
        size_ += sizeof(T);
    }
    std::ofstream& out_;
    std::array<char, 1 << 16> buffer_{};
    std::size_t size_ = 0;
};

void writeLegacyVtk(const SMESH_Mesh& mesh, const std::filesystem::path& path,
                    const std::map<int, int>& regions = {},
                    bool markPrismsAsBoundaryLayer = false,
                    const std::vector<std::pair<int,int>>& uiFaceMap = {},
                    bool binary = false)
{
    if (path.empty()) return;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create VTK output file");

    const SMESHDS_Mesh* data = mesh.GetMeshDS();
    if (!data) throw std::runtime_error("SMESH returned no mesh data");

    std::vector<const SMDS_MeshNode*> nodes;
    std::unordered_map<const SMDS_MeshNode*, std::size_t> nodeIds;
    nodes.reserve(static_cast<std::size_t>(mesh.NbNodes()));
    nodeIds.reserve(static_cast<std::size_t>(mesh.NbNodes()));
    SMDS_NodeIteratorPtr nodeIt = data->nodesIterator();
    while (nodeIt->more())
    {
        const SMDS_MeshNode* node = nodeIt->next();
        nodeIds.emplace(node, nodes.size());
        nodes.push_back(node);
    }

    std::vector<const SMDS_MeshElement*> cells;
    cells.reserve(static_cast<std::size_t>(mesh.NbVolumes()));
    std::size_t cellStorage = 0;
    SMDS_VolumeIteratorPtr volumeIt = data->volumesIterator();
    while (volumeIt->more())
    {
        const SMDS_MeshElement* cell = volumeIt->next();
        if (!cell) continue;
        if (cell->IsPoly()) throw std::runtime_error("Polyhedral VTK export is not supported by this sweep bridge");
        cells.push_back(cell);
        cellStorage += 1 + static_cast<std::size_t>(cell->NbNodes());
    }

    if (binary)
    {
        const auto maxInt = static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max());
        if (cellStorage > maxInt || cells.size() > maxInt || nodes.size() > maxInt)
            throw std::runtime_error("Legacy VTK 32-bit cell storage limit exceeded");

        out << "# vtk DataFile Version 3.0\nTMSR standalone SMESH sweep\nBINARY\n"
               "DATASET UNSTRUCTURED_GRID\nPOINTS " << nodes.size() << " double\n";
        {
            BinaryVtkBuffer bin(out);
            std::size_t nodeCounter = 0;
            for (const auto* node : nodes)
            {
                if ((nodeCounter++ & 8191u) == 0 &&
                    g_netgenCancelRequested.load(std::memory_order_relaxed))
                    throw std::runtime_error("SMESH_CANCELLED: VTK export interrupted");
                bin.float64(node->X());
                bin.float64(node->Y());
                bin.float64(node->Z());
            }
            bin.flush();
        }
        out << "\nCELLS " << cells.size() << ' ' << cellStorage << '\n';
        {
            BinaryVtkBuffer bin(out);
            std::size_t cellCounter = 0;
            for (const auto* cell : cells)
            {
                if ((cellCounter++ & 8191u) == 0 &&
                    g_netgenCancelRequested.load(std::memory_order_relaxed))
                    throw std::runtime_error("SMESH_CANCELLED: VTK export interrupted");
                const std::vector<vtkIdType> ids = resolveVtkCellNodeIds(cell, nodeIds);
                bin.int32(static_cast<std::int32_t>(ids.size()));
                for (const vtkIdType id : ids) bin.int32(static_cast<std::int32_t>(id));
            }
            bin.flush();
        }
        out << "\nCELL_TYPES " << cells.size() << '\n';
        {
            BinaryVtkBuffer bin(out);
            for (const auto* cell : cells) bin.int32(static_cast<std::int32_t>(cell->GetVtkType()));
            bin.flush();
        }
        auto connectivity = vtkSmartPointer<vtkIdTypeArray>::New();
        auto descriptors = vtkSmartPointer<vtkDoubleArray>::New();
        cadBoundaryMetadata(mesh, nodeIds, connectivity, descriptors);
        out << "\nFIELD FieldData " << (uiFaceMap.empty() ? 3 : 4)
            << "\nCadBoundaryConnectivity 1 " << connectivity->GetNumberOfValues() << " int\n";
        {
            BinaryVtkBuffer bin(out);
            for (vtkIdType i = 0; i < connectivity->GetNumberOfValues(); ++i)
                bin.int32(static_cast<std::int32_t>(connectivity->GetValue(i)));
            bin.flush();
        }
        out << "\nCadBoundaryDescriptors 6 " << descriptors->GetNumberOfTuples() << " double\n";
        {
            BinaryVtkBuffer bin(out);
            for (vtkIdType i = 0; i < descriptors->GetNumberOfTuples(); ++i)
                for (int c = 0; c < 6; ++c)
                    bin.float64(descriptors->GetComponent(i, c));
            bin.flush();
        }
        if (!uiFaceMap.empty())
        {
            out << "\nCadFaceUiMap 2 " << uiFaceMap.size() << " int\n";
            BinaryVtkBuffer bin(out);
            for (const auto& [shapeId, uiId] : uiFaceMap)
            {
                bin.int32(shapeId);
                bin.int32(uiId);
            }
            bin.flush();
        }
        auto nativeFacets = caeBoundaryFacets(mesh, nodeIds, 3);
        out << "\nSmeshBoundaryFacets 23 " << nativeFacets->GetNumberOfTuples() << " int\n";
        {
            BinaryVtkBuffer bin(out);
            for (vtkIdType i = 0; i < nativeFacets->GetNumberOfValues(); ++i)
                bin.int32(nativeFacets->GetValue(i));
            bin.flush();
        }
        if (!regions.empty() || markPrismsAsBoundaryLayer)
        {
            out << "\nCELL_DATA " << cells.size() << '\n';
            if (!regions.empty())
            {
                out << "SCALARS matype int 1\nLOOKUP_TABLE default\n";
                BinaryVtkBuffer bin(out);
                for (const auto* cell : cells)
                {
                    const auto it = regions.find(cell->GetShapeID());
                    bin.int32(it == regions.end() ? 0 : it->second);
                }
                bin.flush();
                out << '\n';
            }
            if (markPrismsAsBoundaryLayer)
            {
                out << "SCALARS BoundaryLayerAddedCell int 1\nLOOKUP_TABLE default\n";
                BinaryVtkBuffer bin(out);
                for (const auto* cell : cells)
                    bin.int32(cell->GetEntityType() == SMDSEntity_Penta ? 1 : 0);
                bin.flush();
                out << '\n';
            }
        }
        out.flush();
        if (!out) throw std::runtime_error("Failed while writing binary VTK output");
        return;
    }

    out << "# vtk DataFile Version 3.0\nTMSR standalone SMESH sweep\nASCII\n"
           "DATASET UNSTRUCTURED_GRID\nPOINTS " << nodes.size() << " double\n";
    out << std::setprecision(17);
    {
        std::size_t nodeCounter = 0;
        for (const SMDS_MeshNode* node : nodes)
        {
            if ((nodeCounter++ & 8191u) == 0 &&
                g_netgenCancelRequested.load(std::memory_order_relaxed))
                throw std::runtime_error("SMESH_CANCELLED: VTK export interrupted");
            out << node->X() << ' ' << node->Y() << ' ' << node->Z() << '\n';
        }
    }

    out << "CELLS " << cells.size() << ' ' << cellStorage << '\n';
    {
        std::size_t cellCounter = 0;
        for (const SMDS_MeshElement* cell : cells)
        {
            if ((cellCounter++ & 8191u) == 0 &&
                g_netgenCancelRequested.load(std::memory_order_relaxed))
                throw std::runtime_error("SMESH_CANCELLED: VTK export interrupted");
            const std::vector<vtkIdType> ids = resolveVtkCellNodeIds(cell, nodeIds);
            out << ids.size();
            for (const vtkIdType id : ids) out << ' ' << id;
            out << '\n';
        }
    }
    out << "CELL_TYPES " << cells.size() << '\n';
    for (const SMDS_MeshElement* cell : cells) out << int(cell->GetVtkType()) << '\n';
    auto connectivity = vtkSmartPointer<vtkIdTypeArray>::New();
    auto descriptors = vtkSmartPointer<vtkDoubleArray>::New();
    cadBoundaryMetadata(mesh, nodeIds, connectivity, descriptors);
    out << "FIELD FieldData " << (uiFaceMap.empty() ? 3 : 4)
        << "\nCadBoundaryConnectivity 1 " << connectivity->GetNumberOfValues() << " int\n";
    for (vtkIdType i = 0; i < connectivity->GetNumberOfValues(); ++i) out << connectivity->GetValue(i) << '\n';
    out << "CadBoundaryDescriptors 6 " << descriptors->GetNumberOfTuples() << " double\n";
    for (vtkIdType i = 0; i < descriptors->GetNumberOfTuples(); ++i) {
        for (int component = 0; component < 6; ++component) out << descriptors->GetComponent(i, component) << ' ';
        out << '\n';
    }

    if (!uiFaceMap.empty())
    {
        out << "CadFaceUiMap 2 " << uiFaceMap.size() << " int\n";
        for (const auto& [shapeId, uiId] : uiFaceMap)
            out << shapeId << ' ' << uiId << '\n';
    }

    auto nativeFacets=caeBoundaryFacets(mesh,nodeIds,3);
    out << "SmeshBoundaryFacets 23 " << nativeFacets->GetNumberOfTuples() << " int\n";
    for(vtkIdType i=0;i<nativeFacets->GetNumberOfValues();++i)out<<nativeFacets->GetValue(i)<<'\n';

    if (!regions.empty() || markPrismsAsBoundaryLayer)
    {
        out << "CELL_DATA " << cells.size() << '\n';
        if (!regions.empty())
        {
            out << "SCALARS matype int 1\nLOOKUP_TABLE default\n";
            for (const SMDS_MeshElement* cell : cells)
            {
                const auto it = regions.find(cell->GetShapeID());
                out << (it == regions.end() ? 0 : it->second) << '\n';
            }
        }
        if (markPrismsAsBoundaryLayer)
        {
            out << "SCALARS BoundaryLayerAddedCell int 1\nLOOKUP_TABLE default\n";
            for (const SMDS_MeshElement* cell : cells)
                out << (cell->GetEntityType() == SMDSEntity_Penta ? 1 : 0) << '\n';
        }
    }
    out.flush();
    if (!out) throw std::runtime_error("Failed while writing VTK output");
}

void writeNetgenBinaryVtk(const SMESH_Mesh& mesh, const std::filesystem::path& path,
                          const std::map<int, int>& regions, bool markPrismsAsBoundaryLayer,
                          const std::vector<std::pair<int,int>>& faceBrepMap = {})
{
    if (path.empty()) return;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
    const SMESHDS_Mesh* data = mesh.GetMeshDS();
    if (!data) throw std::runtime_error("SMESH returned no mesh data");

    std::vector<const SMDS_MeshNode*> nodes;
    std::unordered_map<const SMDS_MeshNode*, std::int32_t> nodeIds;
    nodes.reserve(static_cast<std::size_t>(mesh.NbNodes()));
    nodeIds.reserve(static_cast<std::size_t>(mesh.NbNodes()));
    auto nodeIt = data->nodesIterator();
    while (nodeIt->more())
    {
        const auto* node = nodeIt->next();
        if (nodes.size() >= static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()))
            throw std::runtime_error("Legacy VTK 32-bit point index limit exceeded");
        nodeIds.emplace(node, static_cast<std::int32_t>(nodes.size()));
        nodes.push_back(node);
    }

    std::vector<const SMDS_MeshElement*> cells;
    cells.reserve(static_cast<std::size_t>(mesh.NbVolumes()));
    std::uint64_t cellStorage = 0;
    auto volumeIt = data->volumesIterator();
    while (volumeIt->more())
    {
        const auto* cell = volumeIt->next();
        if (!cell) continue;
        if (cell->IsPoly()) throw std::runtime_error("Polyhedral NETGEN VTK export is not supported");
        cells.push_back(cell);
        cellStorage += 1 + static_cast<std::uint64_t>(cell->NbNodes());
    }
    const auto maxInt = static_cast<std::uint64_t>(std::numeric_limits<std::int32_t>::max());
    if (cellStorage > maxInt || cells.size() > maxInt || nodes.size() > maxInt)
        throw std::runtime_error("Legacy VTK 32-bit cell storage limit exceeded");

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) throw std::runtime_error("Cannot create binary NETGEN VTK file");
    out << "# vtk DataFile Version 3.0\nTMSR SMESH NETGEN\nBINARY\n"
           "DATASET UNSTRUCTURED_GRID\nPOINTS " << nodes.size() << " double\n";
    {
        BinaryVtkBuffer bin(out);
        for (const auto* node : nodes)
        {
            bin.float64(node->X());
            bin.float64(node->Y());
            bin.float64(node->Z());
        }
        bin.flush();
    }
    out << "\nCELLS " << cells.size() << ' ' << cellStorage << '\n';
    {
        BinaryVtkBuffer bin(out);
        for (const auto* cell : cells)
        {
            const int count = cell->NbNodes();
            bin.int32(count);
            const auto& vtkOrder = SMDS_MeshCell::toVtkOrder(cell->GetVtkType());
            for (int i = 0; i < count; ++i)
            {
                const int smdsIndex = vtkOrder.empty() ? i : vtkOrder.at(i);
                const auto it = nodeIds.find(cell->GetNode(smdsIndex));
                if (it == nodeIds.end()) throw std::runtime_error("Invalid SMESH cell connectivity");
                bin.int32(it->second);
            }
        }
        bin.flush();
    }
    out << "\nCELL_TYPES " << cells.size() << '\n';
    {
        BinaryVtkBuffer bin(out);
        for (const auto* cell : cells) bin.int32(static_cast<std::int32_t>(cell->GetVtkType()));
        bin.flush();
    }

    // Preserve the original CAD face information consumed by MeshCadBoundary.
    auto connectivity = vtkSmartPointer<vtkIdTypeArray>::New();
    auto descriptors = vtkSmartPointer<vtkDoubleArray>::New();
    cadBoundaryMetadata(mesh, nodeIds, connectivity, descriptors);
    if (connectivity->GetNumberOfValues() > std::numeric_limits<std::int32_t>::max())
        throw std::runtime_error("Legacy VTK CAD boundary field is too large");
    out << "\nFIELD FieldData " << (faceBrepMap.empty()?3:4) << "\nCadBoundaryConnectivity 1 "
        << connectivity->GetNumberOfValues() << " int\n";
    {
        BinaryVtkBuffer bin(out);
        for (vtkIdType i = 0; i < connectivity->GetNumberOfValues(); ++i)
            bin.int32(static_cast<std::int32_t>(connectivity->GetValue(i)));
        bin.flush();
    }
    out << "\nCadBoundaryDescriptors 6 " << descriptors->GetNumberOfTuples() << " double\n";
    {
        BinaryVtkBuffer bin(out);
        for (vtkIdType i = 0; i < descriptors->GetNumberOfTuples(); ++i)
            for (int c = 0; c < 6; ++c)
                bin.float64(descriptors->GetComponent(i, c));
        bin.flush();
    }
    if(!faceBrepMap.empty()) {
        out << "\nCadFaceBrepMap 2 " << faceBrepMap.size() << " int\n";
        BinaryVtkBuffer bin(out);for(const auto& row:faceBrepMap){bin.int32(row.first);bin.int32(row.second);}bin.flush();
    }
    auto nativeFacets = caeBoundaryFacets(mesh, nodeIds, 3);
    out << "\nSmeshBoundaryFacets 23 " << nativeFacets->GetNumberOfTuples() << " int\n";
    { BinaryVtkBuffer bin(out); for (vtkIdType i=0; i<nativeFacets->GetNumberOfValues(); ++i) bin.int32(nativeFacets->GetValue(i)); bin.flush(); }
    if (!regions.empty() || markPrismsAsBoundaryLayer)
    {
        out << "\nCELL_DATA " << cells.size() << '\n';
        if (!regions.empty())
        {
            out << "SCALARS matype int 1\nLOOKUP_TABLE default\n";
            BinaryVtkBuffer bin(out);
            for (const auto* cell : cells)
            {
                const auto it = regions.find(cell->GetShapeID());
                bin.int32(it == regions.end() ? 0 : it->second);
            }
            bin.flush();
            out << '\n';
        }
        if (markPrismsAsBoundaryLayer)
        {
            out << "SCALARS BoundaryLayerAddedCell int 1\nLOOKUP_TABLE default\n";
            BinaryVtkBuffer bin(out);
            for (const auto* cell : cells)
                bin.int32(cell->GetEntityType() == SMDSEntity_Penta ? 1 : 0);
            bin.flush();
            out << '\n';
        }
    }
    out.flush();
    if (!out) throw std::runtime_error("Failed while writing binary NETGEN VTK output");
}

// Opt-in read-only diagnostic; never publish a failed surface as a result.
void dumpFailedSurface(SMESH_Mesh& mesh, const TopoDS_Shape& solid,
                       const std::filesystem::path& path)
{
    if (!std::getenv("CAE_SMESH_DUMP_FAILED_SURFACE")) return;
    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    auto points = vtkSmartPointer<vtkPoints>::New(); points->SetDataTypeToDouble();
    auto nodeIds = vtkSmartPointer<vtkIdTypeArray>::New(); nodeIds->SetName("smds_node_id");
    auto shapeIds = vtkSmartPointer<vtkIntArray>::New(); shapeIds->SetName("smesh_face_id");
    auto elementIds = vtkSmartPointer<vtkIdTypeArray>::New(); elementIds->SetName("smds_element_id");
    std::map<const SMDS_MeshNode*, vtkIdType> indices;
    for (TopExp_Explorer ex(solid, TopAbs_FACE); ex.More(); ex.Next()) {
        auto* sub = mesh.GetSubMesh(ex.Current())->GetSubMeshDS();
        if (!sub) continue;
        auto elements = sub->GetElements();
        while (elements->more()) {
            const auto* element = elements->next();
            if (element->GetType() != SMDSAbs_Face || element->NbCornerNodes() != 3) continue;
            vtkIdType ids[3];
            for (int n = 0; n < 3; ++n) {
                const auto* node = element->GetNode(n);
                auto found = indices.find(node);
                if (found == indices.end()) {
                    const auto id = points->InsertNextPoint(node->X(), node->Y(), node->Z());
                    nodeIds->InsertNextValue(node->GetID());
                    found = indices.emplace(node, id).first;
                }
                ids[n] = found->second;
            }
            grid->InsertNextCell(VTK_TRIANGLE, 3, ids);
            shapeIds->InsertNextValue(mesh.GetMeshDS()->ShapeToIndex(ex.Current()));
            elementIds->InsertNextValue(element->GetID());
        }
    }
    grid->SetPoints(points);
    grid->GetPointData()->AddArray(nodeIds);
    grid->GetCellData()->AddArray(shapeIds);
    grid->GetCellData()->AddArray(elementIds);
    auto writer = vtkSmartPointer<vtkUnstructuredGridWriter>::New();
    writer->SetFileName(path.u8string().c_str()); writer->SetInputData(grid);
    writer->SetFileTypeToBinary();
    if (!writer->Write()) throw std::runtime_error("Cannot save diagnostic surface");
}

void writeBodyFittedVtk(const SMESH_Mesh& mesh, const std::filesystem::path& path,
                        const std::map<int, int>& regions)
{
    if (path.empty()) return;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());

    const SMESHDS_Mesh* data = mesh.GetMeshDS();
    if (!data) throw std::runtime_error("SMESH returned no mesh data");

    auto points = vtkSmartPointer<vtkPoints>::New();
    points->SetDataTypeToDouble();
    std::unordered_map<const SMDS_MeshNode*, vtkIdType> pointIds;
    SMDS_NodeIteratorPtr nodeIt = data->nodesIterator();
    while (nodeIt->more())
    {
        const SMDS_MeshNode* node = nodeIt->next();
        const vtkIdType id = points->InsertNextPoint(node->X(), node->Y(), node->Z());
        pointIds.emplace(node, id);
    }

    auto grid = vtkSmartPointer<vtkUnstructuredGrid>::New();
    grid->SetPoints(points);
    grid->Allocate(static_cast<vtkIdType>(mesh.NbVolumes()));

    auto matype = vtkSmartPointer<vtkIntArray>::New();
    matype->SetName("matype");
    matype->SetNumberOfComponents(1);

    SMDS_VolumeIteratorPtr volumeIt = data->volumesIterator();
    while (volumeIt->more())
    {
        const SMDS_MeshElement* cell = volumeIt->next();
        if (!cell) continue;

        if (!cell->IsPoly())
        {
            const std::vector<vtkIdType> ids = resolveVtkCellNodeIds(cell, pointIds);
            grid->InsertNextCell(static_cast<int>(cell->GetVtkType()), static_cast<vtkIdType>(ids.size()), ids.data());
        }
        else
        {
            SMDS_VolumeTool tool(cell, /*ignoreCentralNodes=*/true);
            tool.SetExternalNormal();

            std::vector<vtkIdType> uniqueIds;
            uniqueIds.reserve(static_cast<std::size_t>(tool.NbNodes()));
            for (int i = 0; i < tool.NbNodes(); ++i)
            {
                const auto found = pointIds.find(tool.GetNodes()[i]);
                if (found == pointIds.end()) throw std::runtime_error("Invalid SMESH polyhedron node");
                uniqueIds.push_back(found->second);
            }

            std::vector<vtkIdType> faces;
            for (int faceIndex = 0; faceIndex < tool.NbFaces(); ++faceIndex)
            {
                const int nbFaceNodes = tool.NbFaceNodes(faceIndex);
                const SMDS_MeshNode** faceNodes = tool.GetFaceNodes(faceIndex);
                faces.push_back(nbFaceNodes);
                for (int n = 0; n < nbFaceNodes; ++n)
                {
                    const auto found = pointIds.find(faceNodes[n]);
                    if (found == pointIds.end()) throw std::runtime_error("Invalid SMESH polyhedron face");
                    faces.push_back(found->second);
                }
            }

            grid->InsertNextCell(VTK_POLYHEDRON,
                                 static_cast<vtkIdType>(uniqueIds.size()), uniqueIds.data(),
                                 static_cast<vtkIdType>(tool.NbFaces()), faces.data());
        }

        const auto region = regions.find(cell->GetShapeID());
        matype->InsertNextValue(region == regions.end() ? 0 : region->second);
    }

    auto connectivity = vtkSmartPointer<vtkIdTypeArray>::New();
    auto descriptors = vtkSmartPointer<vtkDoubleArray>::New();
    cadBoundaryMetadata(mesh, pointIds, connectivity, descriptors);
    grid->GetFieldData()->AddArray(connectivity);
    grid->GetFieldData()->AddArray(descriptors);
    grid->GetCellData()->AddArray(matype);
    grid->GetCellData()->SetActiveScalars("matype");

    auto writer = vtkSmartPointer<vtkUnstructuredGridWriter>::New();
#ifdef _WIN32
    const std::string fileName = path.u8string();
#else
    const std::string fileName = path.string();
#endif
    writer->SetFileName(fileName.c_str());
    writer->SetInputData(grid);
    writer->SetFileTypeToBinary();
    if (!writer->Write()) throw std::runtime_error("Failed while writing Body Fitting VTK output");
}

SMESH_Gen* generator()
{
    // Upstream projection singletons keep the first generator forever.
    static SMESH_Gen* gen = new SMESH_Gen();
    auto& registered = gen->GetStudyContext()->mapHypothesis;
    for (auto it = registered.begin(); it != registered.end(); )
        if (!it->second) it = registered.erase(it); else ++it;
    return gen;
}

void countElements(const SMESH_Mesh& mesh, CaeSMESHSweepResult& result)
{
    result = {mesh.NbNodes(), mesh.NbTriangles(), mesh.NbQuadrangles(),
              mesh.NbTetras(), mesh.NbPyramids(), mesh.NbPrisms(), mesh.NbHexas()};
}

void exportMeshToMemory(const SMESH_Mesh& mesh,
                        const std::map<int, int>& regions,
                        int dimension,
                        CaeSMESHMeshCallback cb,
                        void* ctx)
{
    if (!cb)
        return;
    const SMESHDS_Mesh* data = mesh.GetMeshDS();
    if (!data)
        throw std::runtime_error("SMESH returned no mesh data");

    std::vector<double> pointsBuf;
    pointsBuf.reserve(static_cast<std::size_t>(mesh.NbNodes()) * 3);
    std::unordered_map<const SMDS_MeshNode*, std::int64_t> nodeIds;
    nodeIds.reserve(static_cast<std::size_t>(mesh.NbNodes()));

    std::int64_t nextNodeId = 0;
    SMDS_NodeIteratorPtr nodeIt = data->nodesIterator();
    while (nodeIt->more())
    {
        const SMDS_MeshNode* node = nodeIt->next();
        nodeIds.emplace(node, nextNodeId++);
        pointsBuf.push_back(node->X());
        pointsBuf.push_back(node->Y());
        pointsBuf.push_back(node->Z());
    }

    std::vector<std::int32_t> cellTypes;
    std::vector<std::int64_t> cellOffsets;
    std::vector<std::int64_t> cellConn;
    std::vector<std::int32_t> cellRegions;

    if (dimension == 3)
    {
        cellTypes.reserve(static_cast<std::size_t>(mesh.NbVolumes()));
        cellOffsets.reserve(static_cast<std::size_t>(mesh.NbVolumes()) + 1);
        cellRegions.reserve(static_cast<std::size_t>(mesh.NbVolumes()));
        cellConn.reserve(static_cast<std::size_t>(mesh.NbVolumes()) * 5);
        cellOffsets.push_back(0);

        SMDS_VolumeIteratorPtr volumeIt = data->volumesIterator();
        while (volumeIt->more())
        {
            const SMDS_MeshElement* cell = volumeIt->next();
            if (!cell)
                continue;
            if (cell->IsPoly())
                throw std::runtime_error("Polyhedral memory export is not supported");
            const std::vector<vtkIdType> ids = resolveVtkCellNodeIds(cell, nodeIds);
            cellTypes.push_back(static_cast<std::int32_t>(cell->GetVtkType()));
            for (const vtkIdType id : ids)
                cellConn.push_back(static_cast<std::int64_t>(id));
            cellOffsets.push_back(static_cast<std::int64_t>(cellConn.size()));
            const auto it = regions.find(cell->GetShapeID());
            cellRegions.push_back(it == regions.end() ? 0 : static_cast<std::int32_t>(it->second));
        }
    }
    else
    {
        cellTypes.reserve(static_cast<std::size_t>(mesh.NbFaces()));
        cellOffsets.reserve(static_cast<std::size_t>(mesh.NbFaces()) + 1);
        cellRegions.reserve(static_cast<std::size_t>(mesh.NbFaces()));
        cellConn.reserve(static_cast<std::size_t>(mesh.NbFaces()) * 4);
        cellOffsets.push_back(0);

        SMDS_FaceIteratorPtr faceIt = data->facesIterator();
        while (faceIt->more())
        {
            const SMDS_MeshElement* cell = faceIt->next();
            if (!cell)
                continue;
            const auto& vtkOrder = SMDS_MeshCell::toVtkOrder(cell->GetVtkType());
            const int count = cell->NbNodes();
            cellTypes.push_back(static_cast<std::int32_t>(cell->GetVtkType()));
            for (int i = 0; i < count; ++i)
            {
                const int smdsIndex = vtkOrder.empty() ? i : vtkOrder.at(i);
                const auto found = nodeIds.find(cell->GetNode(smdsIndex));
                if (found == nodeIds.end())
                    throw std::runtime_error("Invalid SMESH surface cell connectivity");
                cellConn.push_back(found->second);
            }
            cellOffsets.push_back(static_cast<std::int64_t>(cellConn.size()));
            const auto it = regions.find(cell->GetShapeID());
            const int region = (it == regions.end()) ? 0 : it->second;
            if (!region)
                throw std::runtime_error("SMESH surface element has no owning CAD Face");
            cellRegions.push_back(static_cast<std::int32_t>(region));
        }
    }

    if (cellTypes.empty())
        throw std::runtime_error(dimension == 3 ? "SMESH produced no volume elements" : "SMESH produced no surface elements");

    std::vector<std::int32_t> facetsBuf;
    auto appendFacet = [&](const SMDS_MeshElement* element, int dim, int region) {
        if (!element || region <= 0 || element->NbNodes() > 20)
            return;
        std::int32_t row[23];
        std::fill(std::begin(row), std::end(row), -1);
        row[0] = dim;
        row[1] = region;
        row[2] = element->NbNodes();
        for (int n = 0; n < element->NbNodes(); ++n)
        {
            const auto found = nodeIds.find(element->GetNode(n));
            if (found == nodeIds.end())
                return;
            row[n + 3] = static_cast<std::int32_t>(found->second);
        }
        facetsBuf.insert(facetsBuf.end(), std::begin(row), std::end(row));
    };

    for (int dim = 0; dim < dimension; ++dim)
    {
        TopTools_IndexedMapOfShape shapes;
        TopExp::MapShapes(mesh.GetShapeToMesh(),
                          dim == 0 ? TopAbs_VERTEX : (dim == 1 ? TopAbs_EDGE : TopAbs_FACE),
                          shapes);
        std::map<int, int> indices;
        for (int i = 1; i <= shapes.Extent(); ++i)
            indices[data->ShapeToIndex(shapes(i))] = i;
        if (dim == 0)
        {
            auto it = data->nodesIterator();
            while (it->more())
            {
                const auto* node = it->next();
                const auto found = indices.find(node->GetShapeID());
                if (found == indices.end())
                    continue;
                const auto idIt = nodeIds.find(node);
                if (idIt == nodeIds.end())
                    continue;
                std::int32_t row[23];
                std::fill(std::begin(row), std::end(row), -1);
                row[0] = 0;
                row[1] = found->second;
                row[2] = 1;
                row[3] = static_cast<std::int32_t>(idIt->second);
                facetsBuf.insert(facetsBuf.end(), std::begin(row), std::end(row));
            }
        }
        else if (dim == 1)
        {
            auto it = data->edgesIterator();
            while (it->more())
            {
                const auto* e = it->next();
                appendFacet(e, dim, indices[e->GetShapeID()]);
            }
        }
        else
        {
            auto it = data->facesIterator();
            while (it->more())
            {
                const auto* e = it->next();
                appendFacet(e, dim, indices[e->GetShapeID()]);
            }
        }
    }

    CaeSMESHMemoryMesh mm{};
    mm.points = pointsBuf.data();
    mm.nodeCount = nextNodeId;
    mm.cellTypes = cellTypes.data();
    mm.cellOffsets = cellOffsets.data();
    mm.cellConn = cellConn.data();
    mm.cellCount = static_cast<std::int64_t>(cellTypes.size());
    mm.cellRegions = cellRegions.data();
    mm.boundaryFacets = facetsBuf.data();
    mm.boundaryFacetCount = static_cast<std::int64_t>(facetsBuf.size() / 23);
    mm.dimension = dimension;
    cb(ctx, &mm);
}
