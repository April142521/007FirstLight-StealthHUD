#pragma once

#include <cstdint>
#include <vector>

#include <Glacier/ZMath.hpp>

class ZPathfinder;

struct NavBlockedOBB {
    SVector3 m_Center{};
    SVector3 m_AxisX{1.0f, 0.0f, 0.0f};
    SVector3 m_AxisY{0.0f, 1.0f, 0.0f};
    SVector3 m_AxisZ{0.0f, 0.0f, 1.0f};
    SVector3 m_HalfSize{};
    SVector3 m_AabbMin{};
    SVector3 m_AabbMax{};
    float m_PenaltyMeters = 180.0f;
    bool m_IsLockedDoor = false;
};

struct NavPathResult {
    bool m_Valid = false;
    bool m_IsPartial = false;         // True when goal is unreachable via walkable navmesh (climb / vent / unlinked)
    bool m_CrossedLockedDoor = false; // True when every walkable route had to pass through a locked/disabled door or blocker
    float m_PathLengthMeters = 0.0f;
    float m_RemainingGapMeters = 0.0f;
    std::vector<SVector3> m_Points;           // Smooth unlocked ground-hugging points (stops at locked door if blocked)
    std::vector<SVector3> m_LockedTailPoints; // Smooth continuation behind the first locked door/blocker (amber dashed)
    SVector3 m_GoalPos{0.0f, 0.0f, 0.0f};     // Exact collectible world position
};

struct NavGraphStats {
    size_t m_LoadedTiles = 0;
    size_t m_NodeCount = 0;
    size_t m_EdgeCount = 0;
    size_t m_StitchedEdges = 0;
    size_t m_ActiveObstacles = 0;
    size_t m_TrackedDoors = 0;
    size_t m_LockedDoors = 0;
    double m_BuildMs = 0.0;
};

class NavPathfinder {
  public:
    void Clear();

    // Rebuilds walkable polygon graph from live ZPathfinder::m_aLoadedNavMeshes (game thread only).
    // Skips redundant rebuilds when loaded tile resources are unchanged unless p_Force is true.
    bool RebuildFromPathfinder(ZPathfinder* p_Pathfinder, bool p_Force = false);

    // Computes a smooth walkable path from player feet to goalPos, penalizing dynamic obstacles and locked doors (game thread only).
    NavPathResult ComputePath(
        ZPathfinder* p_Pathfinder,
        const SVector3& p_StartPos,
        const SVector3& p_GoalPos,
        bool p_AvoidDynamicObstacles = true,
        const std::vector<NavBlockedOBB>& p_ExtraBlockers = {}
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

    void SnapshotDynamicObstacles(ZPathfinder* p_Pathfinder, std::vector<NavBlockedOBB>& p_Out) const;
    static bool PointInsideOBB(const SVector3& p_Pt, const NavBlockedOBB& p_Obb, float p_Margin);
    static float EvaluateEdgeBlockerPenalty(
        const SVector3& p_From,
        const SVector3& p_Mid,
        const SVector3& p_To,
        const std::vector<NavBlockedOBB>& p_Blockers,
        bool& p_OutHitLockedDoor
    );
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
    uint64_t m_LastTileFingerprint = 0;
    NavGraphStats m_Stats{};

  public:
    NavPathfinder() = default;
    ~NavPathfinder();
    NavPathfinder(const NavPathfinder&) = delete;
    NavPathfinder& operator=(const NavPathfinder&) = delete;
};
