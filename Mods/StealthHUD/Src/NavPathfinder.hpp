#pragma once

#include <cstdint>
#include <vector>

#include <Glacier/ZMath.hpp>

class ZPathfinder;

struct NavPathResult {
    bool m_Valid = false;
    bool m_IsPartial = false; // True when goal is unreachable via walkable navmesh (locked door / climb / vent)
    float m_PathLengthMeters = 0.0f;
    float m_RemainingGapMeters = 0.0f;
    std::vector<SVector3> m_Points;      // Smooth walkable ground-hugging points (lifted slightly above floor)
    SVector3 m_GoalPos{0.0f, 0.0f, 0.0f}; // Exact collectible world position
};

struct NavGraphStats {
    size_t m_LoadedTiles = 0;
    size_t m_NodeCount = 0;
    size_t m_EdgeCount = 0;
    size_t m_StitchedEdges = 0;
    size_t m_ActiveObstacles = 0;
    double m_BuildMs = 0.0;
};

class NavPathfinder {
  public:
    void Clear();

    // Rebuilds walkable polygon graph from live ZPathfinder::m_aLoadedNavMeshes (game thread only).
    bool RebuildFromPathfinder(ZPathfinder* p_Pathfinder);

    // Computes a smooth walkable path from player feet to goalPos, avoiding impassable dynamic obstacles (game thread only).
    NavPathResult ComputePath(
        ZPathfinder* p_Pathfinder,
        const SVector3& p_StartPos,
        const SVector3& p_GoalPos,
        bool p_AvoidDynamicObstacles = true
    ) const;

    bool HasGraph() const {
        return !m_Nodes.empty();
    }

    const NavGraphStats& GetStats() const {
        return m_Stats;
    }

  private:
    struct NavEdge {
        uint32_t m_ToNode = 0;
        SVector3 m_PortalA{};
        SVector3 m_PortalB{};
        SVector3 m_PortalMid{};
        float m_Cost = 0.0f;
        bool m_IsStitched = false;
    };

    struct NavNode {
        SVector3 m_Center{};
        float m_Radius = 0.5f;
        float m_MinZ = 0.0f;
        float m_MaxZ = 0.0f;
        uint32_t m_MeshIdx = 0;
        uint32_t m_FirstVert = 0;
        uint16_t m_VertCount = 0;
        uint16_t m_CostMult = 1;
        uint32_t m_FirstEdge = 0;
        uint32_t m_EdgeCount = 0;
    };

    struct DynamicObstacleOBB {
        SVector3 m_Center{};
        SVector3 m_AxisX{};
        SVector3 m_AxisY{};
        SVector3 m_AxisZ{};
        SVector3 m_HalfSize{};
        SVector3 m_AabbMin{};
        SVector3 m_AabbMax{};
    };

    void SnapshotDynamicObstacles(ZPathfinder* p_Pathfinder, std::vector<DynamicObstacleOBB>& p_Out) const;
    static bool PointInsideAnyObstacle(const SVector3& p_Pt, const std::vector<DynamicObstacleOBB>& p_Obstacles, float p_Margin);
    bool PointInPolygon2D(const NavNode& p_Node, float p_X, float p_Y) const;
    int32_t FindNearestNode(const SVector3& p_Pos, bool p_IsCollectibleTarget, float p_MaxRadius) const;
    static void SmoothPathFunnel(
        const SVector3& p_Start,
        const SVector3& p_End,
        const std::vector<std::pair<SVector3, SVector3>>& p_Portals,
        std::vector<SVector3>& p_OutPoints
    );

    std::vector<NavNode> m_Nodes;
    std::vector<SVector3> m_AllVerts;
    std::vector<NavEdge> m_Edges;
    void* m_SpatialIndex = nullptr;
    NavGraphStats m_Stats{};

  public:
    NavPathfinder() = default;
    ~NavPathfinder();
    NavPathfinder(const NavPathfinder&) = delete;
    NavPathfinder& operator=(const NavPathfinder&) = delete;
};
