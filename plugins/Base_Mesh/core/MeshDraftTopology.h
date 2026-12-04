#pragma once

#include <vtkCellArray.h>
#include <vtkPoints.h>
#include <vtkUnsignedCharArray.h>
#include <vtkUnstructuredGrid.h>
#include <vtkWeakPointer.h>

// Draft selections store cell and face IDs. Material and layer edits can
// change the grid's MTime without changing what those IDs refer to.
class MeshDraftTopology
{
public:
    void capture(vtkUnstructuredGrid* grid)
    {
        m_cells = grid ? grid->GetCells() : nullptr;
        m_types = grid ? grid->GetCellTypesArray() : nullptr;
        m_points = grid ? grid->GetPoints() : nullptr;
        m_cellsTime = m_cells ? m_cells->GetMTime() : 0;
        m_typesTime = m_types ? m_types->GetMTime() : 0;
        m_pointsTime = m_points ? m_points->GetMTime() : 0;
    }

    bool matches(vtkUnstructuredGrid* grid) const
    {
        return grid && m_cells && m_types && m_points
            && m_cells.GetPointer() == grid->GetCells() && m_cellsTime == m_cells->GetMTime()
            && m_types.GetPointer() == grid->GetCellTypesArray() && m_typesTime == m_types->GetMTime()
            && m_points.GetPointer() == grid->GetPoints() && m_pointsTime == m_points->GetMTime();
    }

private:
    vtkWeakPointer<vtkCellArray> m_cells;
    vtkWeakPointer<vtkUnsignedCharArray> m_types;
    vtkWeakPointer<vtkPoints> m_points;
    vtkMTimeType m_cellsTime = 0;
    vtkMTimeType m_typesTime = 0;
    vtkMTimeType m_pointsTime = 0;
};
