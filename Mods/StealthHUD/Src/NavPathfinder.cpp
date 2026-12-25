#include "NavPathfinder.hpp"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <queue>
#include <unordered_map>
#include <unordered_set>

#include <Glacier/ZPathfinder.hpp>
#include <Logging.hpp>
#include <NavPower.hpp>

namespace {
    constexpr float k_NodeGridCell = 4.0f;
    constexpr float k_SeamGridCell = 2.0f;
    constexpr float k_FloorLiftZ = 0.13f;
    constexpr size_t k_MaxNavMeshBytes = 64 * 1024 * 1024;
    constexpr size_t k_MaxAStarExpansions = 35000;

    inline float Dist3(const SVector3& a, const SVector3& b) noexcept {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        const float dz = a.z - b.z;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    inline float Dist2DSq(const SVector3& a, const SVector3& b) noexcept {
        const float dx = a.x - b.x;
        const float dy = a.y - b.y;
        return dx * dx + dy * dy;
    }

    inline bool IsFiniteVec3(const SVector3& v) noexcept {
        return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z)
               && std::fabs(v.x) < 100000.0f && std::fabs(v.y) < 100000.0f && std::fabs(v.z) < 100000.0f;
    }

    // Isolated SEH helpers (no C++ destructors inside __try).
    bool SafeCopyNavBuffer(const void* p_Src, size_t p_Size, uint8_t* p_Dst) noexcept {
        if (!p_Src || !p_Dst || p_Size == 0 || p_Size > k_MaxNavMeshBytes) {
            return false;
        }
        __try {
            std::memcpy(p_Dst, p_Src, p_Size);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    struct RawLoadedMeshMeta {
        const void* m_Data = nullptr;
        size_t m_Size = 0;
        bool m_HasTransform = false;
        SMatrix m_Transform{};
    };

    bool SafeReadLoadedMeshMeta(const ZPathfinder* p_Pf, size_t p_Index, RawLoadedMeshMeta* p_Out) noexcept {
        if (!p_Pf || !p_Out) {
            return false;
        }
        __try {
            if (p_Index >= p_Pf->m_aLoadedNavMeshes.size()) {
                return false;
            }
            const auto& s_Mesh = p_Pf->m_aLoadedNavMeshes[p_Index];
            if (!s_Mesh.m_pNavpowerResource || s_Mesh.m_nNavpowerResourceSize < sizeof(NavPower::Binary::Header)
                || s_Mesh.m_nNavpowerResourceSize > k_MaxNavMeshBytes) {
                return false;
            }
            p_Out->m_Data = s_Mesh.m_pNavpowerResource;
            p_Out->m_Size = static_cast<size_t>(s_Mesh.m_nNavpowerResourceSize);
            p_Out->m_HasTransform = s_Mesh.m_bHasTransform;
            p_Out->m_Transform = s_Mesh.m_Transform;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeGetLoadedMeshCount(const ZPathfinder* p_Pf, size_t* p_OutCount) noexcept {
        if (!p_Pf || !p_OutCount) {
            return false;
        }
        __try {
            const size_t s_Count = p_Pf->m_aLoadedNavMeshes.size();
            if (s_Count > 4096) {
                return false;
            }
            *p_OutCount = s_Count;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    struct RawObstacleData {
        SMatrix m_Transform{};
        float4 m_HalfSize{};
        EPFObstacleBehavior m_Behavior = EPFObstacleBehavior::ePFOB_Legacy;
        uint32_t m_BlockerFlags = 0;
    };

    bool SafeGetObstacleCount(const ZPathfinder* p_Pf, size_t* p_OutCount) noexcept {
        if (!p_Pf || !p_OutCount) {
            return false;
        }
        __try {
            if (!p_Pf->m_obstacleManager) {
                *p_OutCount = 0;
                return true;
            }
            const auto* s_Mgr = static_cast<const ZPFObstacleManager*>(p_Pf->m_obstacleManager);
            const size_t s_Count = s_Mgr->m_obstacles.size();
            if (s_Count > 16384) {
                return false;
            }
            *p_OutCount = s_Count;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool SafeReadObstacle(const ZPathfinder* p_Pf, size_t p_Index, RawObstacleData* p_Out) noexcept {
        if (!p_Pf || !p_Out) {
            return false;
        }
        __try {
            const auto* s_Mgr = static_cast<const ZPFObstacleManager*>(p_Pf->m_obstacleManager);
            if (!s_Mgr || p_Index >= s_Mgr->m_obstacles.size()) {
                return false;
            }
            const auto* s_Internal = static_cast<const ZPFObstacleInternal*>(s_Mgr->m_obstacles[p_Index].m_internal.GetTarget());
            if (!s_Internal) {
                return false;
            }
            p_Out->m_Transform = s_Internal->m_transform;
            p_Out->m_HalfSize = s_Internal->m_halfSize;
            p_Out->m_Behavior = s_Internal->m_Behavior;
            p_Out->m_BlockerFlags = s_Internal->m_ObstacleBlockerFlags;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    inline float TriArea2D(const SVector3& a, const SVector3& b, const SVector3& c) noexcept {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    }

    inline bool AlmostEqual2D(const SVector3& a, const SVector3& b, float p_EpsSq = 1e-4f) noexcept {
        return Dist2DSq(a, b) <= p_EpsSq;
    }

    inline SVector3 Lerp3(const SVector3& a, const SVector3& b, float t) noexcept {
        return SVector3(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t);
    }
}

using SpatialHashMap = std::unordered_map<
    struct NavCellKeyInternal,
    std::vector<uint32_t>,
    struct NavCellKeyInternalHash
>;

struct NavCellKeyInternal {
    int32_t x = 0;
    int32_t y = 0;
    int32_t z = 0;

    bool operator==(const NavCellKeyInternal& o) const noexcept {
        return x == o.x && y == o.y && z == o.z;
    }
};

struct NavCellKeyInternalHash {
    size_t operator()(const NavCellKeyInternal& k) const noexcept {
        uint64_t h = static_cast<uint64_t>(static_cast<uint32_t>(k.x)) * 73856093ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.y)) * 19349663ULL;
        h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.z)) * 83492791ULL;
        return static_cast<size_t>(h);
    }
};

NavPathfinder::~NavPathfinder() {
    Clear();
}

void NavPathfinder::Clear() {
    m_Nodes.clear();
    m_AllVerts.clear();
    m_Edges.clear();
    if (m_SpatialIndex) {
        delete static_cast<SpatialHashMap*>(m_SpatialIndex);
        m_SpatialIndex = nullptr;
    }
    m_LastTileFingerprint = 0;
    m_Stats = {};
}

bool NavPathfinder::RebuildFromPathfinder(ZPathfinder* p_Pathfinder, bool p_Force) {
    if (!p_Pathfinder) {
        Clear();
        return false;
    }

    size_t s_MeshCount = 0;
    if (!SafeGetLoadedMeshCount(p_Pathfinder, &s_MeshCount) || s_MeshCount == 0) {
        Clear();
        return false;
    }

    // Compute fast fingerprint of loaded NavMesh resource pointers + sizes so moving/dynamic props
    // that repeatedly trigger AddLoadedNavMesh without changing static tile sets don't cause frame hitches.
    uint64_t s_Fingerprint = 1469598103934665603ULL ^ static_cast<uint64_t>(s_MeshCount);
    for (size_t s_Mi = 0; s_Mi < s_MeshCount; ++s_Mi) {
        RawLoadedMeshMeta s_Meta{};
        if (!SafeReadLoadedMeshMeta(p_Pathfinder, s_Mi, &s_Meta)) {
            continue;
        }
        s_Fingerprint ^= reinterpret_cast<uint64_t>(s_Meta.m_Data);
        s_Fingerprint *= 1099511628211ULL;
        s_Fingerprint ^= static_cast<uint64_t>(s_Meta.m_Size);
        s_Fingerprint *= 1099511628211ULL;
    }

    if (!p_Force && !m_Nodes.empty() && s_Fingerprint == m_LastTileFingerprint) {
        return true;
    }

    const auto s_Start = std::chrono::steady_clock::now();
    Clear();
    m_LastTileFingerprint = s_Fingerprint;

    struct TempAdj {
        uint32_t m_FromNode = 0;
        uint32_t m_ToNode = 0;
        SVector3 m_PortalA{};
        SVector3 m_PortalB{};
        bool m_IsStitched = false;
    };

    struct BoundaryEdge {
        uint32_t m_Node = 0;
        uint32_t m_MeshIdx = 0;
        SVector3 m_A{};
        SVector3 m_B{};
        SVector3 m_Mid{};
        float m_Len = 0.0f;
        bool m_IsPortal = false;
    };

    std::vector<TempAdj> s_AllAdjs;
    std::vector<BoundaryEdge> s_BoundaryEdges;
    std::vector<uint8_t> s_CopyBuf;
    size_t s_LoadedTiles = 0;

    for (size_t s_Mi = 0; s_Mi < s_MeshCount; ++s_Mi) {
        RawLoadedMeshMeta s_Meta{};
        if (!SafeReadLoadedMeshMeta(p_Pathfinder, s_Mi, &s_Meta)) {
            continue;
        }

        s_CopyBuf.resize(s_Meta.m_Size);
        if (!SafeCopyNavBuffer(s_Meta.m_Data, s_Meta.m_Size, s_CopyBuf.data())) {
            continue;
        }

        const uint8_t* s_Base = s_CopyBuf.data();
        const size_t s_TotalLen = s_CopyBuf.size();
        if (s_TotalLen < sizeof(NavPower::Binary::Header)) {
            continue;
        }

        const auto* s_FileHdr = reinterpret_cast<const NavPower::Binary::Header*>(s_Base);
        if (s_FileHdr->m_version != 2) {
            continue;
        }

        const size_t s_ImageEnd = std::min<size_t>(s_TotalLen, sizeof(NavPower::Binary::Header) + s_FileHdr->m_imageSize);
        size_t s_Pos = sizeof(NavPower::Binary::Header);
        bool s_TileHadNodes = false;

        auto s_TransformPt = [&](const SVector3& p_Local) -> SVector3 {
            if (!s_Meta.m_HasTransform) {
                return p_Local;
            }
            const float4 s_Out = s_Meta.m_Transform.WVectorTransform(float4(p_Local.x, p_Local.y, p_Local.z, 1.0f));
            return SVector3(s_Out.x, s_Out.y, s_Out.z);
        };

        while (s_Pos + sizeof(NavPower::Binary::SectionHeader) <= s_ImageEnd) {
            const auto* s_SecHdr = reinterpret_cast<const NavPower::Binary::SectionHeader*>(s_Base + s_Pos);
            s_Pos += sizeof(NavPower::Binary::SectionHeader);

            if (s_SecHdr->m_size == 0 || s_Pos + s_SecHdr->m_size > s_ImageEnd) {
                break;
            }

            const size_t s_SecEnd = s_Pos + s_SecHdr->m_size;
            if (s_Pos + sizeof(NavPower::Binary::NavSetHeader) > s_SecEnd) {
                s_Pos = s_SecEnd;
                continue;
            }

            const auto* s_SetHdr = reinterpret_cast<const NavPower::Binary::NavSetHeader*>(s_Base + s_Pos);
            size_t s_Cur = s_Pos + sizeof(NavPower::Binary::NavSetHeader);

            for (uint32_t s_Gi = 0; s_Gi < s_SetHdr->m_numGraphs; ++s_Gi) {
                if (s_Cur + sizeof(NavPower::Binary::NavGraphHeader) > s_SecEnd) {
                    break;
                }

                const size_t s_GraphStart = s_Cur;
                const auto* s_GraphHdr = reinterpret_cast<const NavPower::Binary::NavGraphHeader*>(s_Base + s_GraphStart);
                if (s_GraphHdr->m_totalBytes < sizeof(NavPower::Binary::NavGraphHeader)
                    || s_GraphStart + s_GraphHdr->m_totalBytes > s_SecEnd) {
                    break;
                }

                const size_t s_GraphEnd = s_GraphStart + s_GraphHdr->m_totalBytes;
                const size_t s_AreasBegin = s_GraphStart + sizeof(NavPower::Binary::NavGraphHeader);
                const size_t s_AreasEnd = std::min(s_GraphEnd, s_AreasBegin + s_GraphHdr->m_areaBytes);

                // Standard humanoid walkable navmesh lives on layer 0.
                if (s_GraphHdr->m_layer == 0 && s_AreasEnd > s_AreasBegin) {
                    struct PendingAreaEdge {
                        uint32_t m_FromNode = 0;
                        size_t m_AdjRelOffset = 0;
                        SVector3 m_A{};
                        SVector3 m_B{};
                        bool m_IsPortal = false;
                    };

                    std::unordered_map<size_t, uint32_t> s_RelOffToNode;
                    std::vector<PendingAreaEdge> s_PendingEdges;
                    s_RelOffToNode.reserve(256);

                    size_t s_APos = s_AreasBegin;
                    while (s_APos + sizeof(NavPower::Binary::Area) <= s_AreasEnd) {
                        const size_t s_AreaRelOff = s_APos - s_GraphStart;
                        auto s_AreaCopy = *reinterpret_cast<const NavPower::Binary::Area*>(s_Base + s_APos);
                        s_APos += sizeof(NavPower::Binary::Area);

                        const uint32_t s_NumEdges = s_AreaCopy.m_flags.GetNumEdges();
                        if (s_NumEdges == 0 || s_APos + s_NumEdges * sizeof(NavPower::Binary::Edge) > s_AreasEnd) {
                            break;
                        }

                        const auto* s_EdgesPtr = reinterpret_cast<const NavPower::Binary::Edge*>(s_Base + s_APos);
                        s_APos += s_NumEdges * sizeof(NavPower::Binary::Edge);

                        if (s_NumEdges < 3) {
                            continue;
                        }
                        if (s_AreaCopy.m_flags.IsImpassable() && !s_AreaCopy.m_flags.ApplyObCostWhenFlagsDontMatch()) {
                            continue;
                        }

                        const uint32_t s_FirstVert = static_cast<uint32_t>(m_AllVerts.size());
                        SVector3 s_Sum{0.0f, 0.0f, 0.0f};
                        float s_MinZ = std::numeric_limits<float>::max();
                        float s_MaxZ = -std::numeric_limits<float>::max();
                        bool s_BadVert = false;

                        for (uint32_t e = 0; e < s_NumEdges; ++e) {
                            const SVector3 s_W = s_TransformPt(s_EdgesPtr[e].m_pos);
                            if (!IsFiniteVec3(s_W)) {
                                s_BadVert = true;
                                break;
                            }
                            m_AllVerts.push_back(s_W);
                            s_Sum.x += s_W.x;
                            s_Sum.y += s_W.y;
                            s_Sum.z += s_W.z;
                            s_MinZ = std::min(s_MinZ, s_W.z);
                            s_MaxZ = std::max(s_MaxZ, s_W.z);
                        }

                        if (s_BadVert) {
                            m_AllVerts.resize(s_FirstVert);
                            continue;
                        }

                        const float s_InvN = 1.0f / static_cast<float>(s_NumEdges);
                        NavNode s_Node{};
                        s_Node.m_Center = SVector3(s_Sum.x * s_InvN, s_Sum.y * s_InvN, s_Sum.z * s_InvN);
                        s_Node.m_Radius = std::clamp(s_AreaCopy.m_radius, 0.25f, 30.0f);
                        s_Node.m_MinZ = s_MinZ;
                        s_Node.m_MaxZ = s_MaxZ;
                        s_Node.m_MeshIdx = static_cast<uint32_t>(s_Mi);
                        s_Node.m_FirstVert = s_FirstVert;
                        s_Node.m_VertCount = static_cast<uint16_t>(s_NumEdges);

                        const uint32_t s_ObMult = s_AreaCopy.m_flags.GetObCostMult();
                        const uint32_t s_StMult = s_AreaCopy.m_flags.GetStaticCostMult();
                        s_Node.m_CostMult = static_cast<uint16_t>(std::max<uint32_t>(1, std::max(s_ObMult, s_StMult)));

                        const uint32_t s_NodeIdx = static_cast<uint32_t>(m_Nodes.size());
                        m_Nodes.push_back(s_Node);
                        s_RelOffToNode.emplace(s_AreaRelOff, s_NodeIdx);
                        s_TileHadNodes = true;

                        for (uint32_t e = 0; e < s_NumEdges; ++e) {
                            const SVector3& s_A = m_AllVerts[s_FirstVert + e];
                            const SVector3& s_B = m_AllVerts[s_FirstVert + ((e + 1) % s_NumEdges)];
                            const size_t s_AdjOff = reinterpret_cast<uintptr_t>(s_EdgesPtr[e].m_pAdjArea);
                            const bool s_IsPortal = (s_EdgesPtr[e].GetType() == NavPower::EDGE_PORTAL);
                            if (s_AdjOff != 0) {
                                s_PendingEdges.push_back({s_NodeIdx, s_AdjOff, s_A, s_B, s_IsPortal});
                            }
                            else {
                                const float s_Len = Dist3(s_A, s_B);
                                if (s_Len >= 0.22f) {
                                    s_BoundaryEdges.push_back({
                                        s_NodeIdx,
                                        static_cast<uint32_t>(s_Mi),
                                        s_A,
                                        s_B,
                                        Lerp3(s_A, s_B, 0.5f),
                                        s_Len,
                                        s_IsPortal,
                                    });
                                }
                            }
                        }
                    }

                    // Resolve intra-graph adjacency offsets into node indices.
                    for (const auto& s_Pe : s_PendingEdges) {
                        auto s_It = s_RelOffToNode.find(s_Pe.m_AdjRelOffset);
                        if (s_It != s_RelOffToNode.end() && s_It->second != s_Pe.m_FromNode) {
                            s_AllAdjs.push_back({s_Pe.m_FromNode, s_It->second, s_Pe.m_A, s_Pe.m_B, false});
                        }
                    }
                }

                s_Cur = s_GraphEnd;
            }

            s_Pos = s_SecEnd;
        }

        if (s_TileHadNodes) {
            ++s_LoadedTiles;
        }
    }

    if (m_Nodes.empty()) {
        return false;
    }

    // Stitch boundary edges across separate loaded navmesh tiles (and explicit portal seams)
    // using true segment-overlap geometry so unequal-length neighboring tile edges stitch cleanly.
    size_t s_StitchedCount = 0;
    if (!s_BoundaryEdges.empty()) {
        std::unordered_map<NavCellKeyInternal, std::vector<uint32_t>, NavCellKeyInternalHash> s_SeamGrid;
        s_SeamGrid.reserve(s_BoundaryEdges.size() * 2);

        auto s_CellCoord = [](float v) -> int32_t {
            return static_cast<int32_t>(std::floor(v / k_SeamGridCell));
        };

        for (uint32_t i = 0; i < static_cast<uint32_t>(s_BoundaryEdges.size()); ++i) {
            const auto& s_E = s_BoundaryEdges[i];
            const int32_t x0 = s_CellCoord(std::min(s_E.m_A.x, s_E.m_B.x) - 0.55f);
            const int32_t x1 = s_CellCoord(std::max(s_E.m_A.x, s_E.m_B.x) + 0.55f);
            const int32_t y0 = s_CellCoord(std::min(s_E.m_A.y, s_E.m_B.y) - 0.55f);
            const int32_t y1 = s_CellCoord(std::max(s_E.m_A.y, s_E.m_B.y) + 0.55f);
            const int32_t z0 = s_CellCoord(std::min(s_E.m_A.z, s_E.m_B.z) - 0.85f);
            const int32_t z1 = s_CellCoord(std::max(s_E.m_A.z, s_E.m_B.z) + 0.85f);

            int s_Inserted = 0;
            for (int32_t cx = x0; cx <= x1 && s_Inserted < 64; ++cx) {
                for (int32_t cy = y0; cy <= y1 && s_Inserted < 64; ++cy) {
                    for (int32_t cz = z0; cz <= z1 && s_Inserted < 64; ++cz) {
                        s_SeamGrid[{cx, cy, cz}].push_back(i);
                        ++s_Inserted;
                    }
                }
            }
        }

        std::unordered_set<uint64_t> s_TestedPairs;
        std::unordered_set<uint64_t> s_StitchedNodePairs;
        s_TestedPairs.reserve(s_BoundaryEdges.size() * 4);

        for (const auto& [s_Cell, s_Bucket] : s_SeamGrid) {
            (void)s_Cell;
            const size_t s_BSize = s_Bucket.size();
            for (size_t bi = 0; bi < s_BSize; ++bi) {
                const uint32_t i = s_Bucket[bi];
                const auto& s_E1 = s_BoundaryEdges[i];

                const float s_Dx1 = s_E1.m_B.x - s_E1.m_A.x;
                const float s_Dy1 = s_E1.m_B.y - s_E1.m_A.y;
                const float s_L1 = std::sqrt(s_Dx1 * s_Dx1 + s_Dy1 * s_Dy1);
                if (s_L1 < 0.15f) {
                    continue;
                }
                const float s_Ux1 = s_Dx1 / s_L1;
                const float s_Uy1 = s_Dy1 / s_L1;
                const float s_Nx1 = -s_Uy1;
                const float s_Ny1 = s_Ux1;

                for (size_t bj = bi + 1; bj < s_BSize; ++bj) {
                    const uint32_t j = s_Bucket[bj];
                    const uint32_t s_Lo = std::min(i, j);
                    const uint32_t s_Hi = std::max(i, j);
                    const uint64_t s_PairKey = (static_cast<uint64_t>(s_Lo) << 32) | static_cast<uint64_t>(s_Hi);
                    if (!s_TestedPairs.insert(s_PairKey).second) {
                        continue;
                    }

                    const auto& s_E2 = s_BoundaryEdges[j];
                    if (s_E1.m_Node == s_E2.m_Node) {
                        continue;
                    }
                    // Only stitch across different tiles (or explicit portal edges) to avoid punching through walls.
                    if (s_E1.m_MeshIdx == s_E2.m_MeshIdx && !(s_E1.m_IsPortal && s_E2.m_IsPortal)) {
                        continue;
                    }

                    const uint32_t s_NLo = std::min(s_E1.m_Node, s_E2.m_Node);
                    const uint32_t s_NHi = std::max(s_E1.m_Node, s_E2.m_Node);
                    const uint64_t s_NodeKey = (static_cast<uint64_t>(s_NLo) << 32) | static_cast<uint64_t>(s_NHi);
                    if (s_StitchedNodePairs.count(s_NodeKey) != 0) {
                        continue;
                    }

                    const float s_Dx2 = s_E2.m_B.x - s_E2.m_A.x;
                    const float s_Dy2 = s_E2.m_B.y - s_E2.m_A.y;
                    const float s_L2 = std::sqrt(s_Dx2 * s_Dx2 + s_Dy2 * s_Dy2);
                    if (s_L2 < 0.15f) {
                        continue;
                    }
                    const float s_AbsDot = std::fabs((s_Dx1 * s_Dx2 + s_Dy1 * s_Dy2) / (s_L1 * s_L2));
                    if (s_AbsDot < 0.78f) {
                        continue;
                    }

                    // Perpendicular 2D distance from E2 endpoints to E1's infinite line.
                    const float s_PerpA = (s_E2.m_A.x - s_E1.m_A.x) * s_Nx1 + (s_E2.m_A.y - s_E1.m_A.y) * s_Ny1;
                    const float s_PerpB = (s_E2.m_B.x - s_E1.m_A.x) * s_Nx1 + (s_E2.m_B.y - s_E1.m_A.y) * s_Ny1;
                    if (std::min(std::fabs(s_PerpA), std::fabs(s_PerpB)) > 0.50f
                        || std::fabs(0.5f * (s_PerpA + s_PerpB)) > 0.55f) {
                        continue;
                    }

                    // 1D overlap interval along E1's tangent axis.
                    const float s_TA = (s_E2.m_A.x - s_E1.m_A.x) * s_Ux1 + (s_E2.m_A.y - s_E1.m_A.y) * s_Uy1;
                    const float s_TB = (s_E2.m_B.x - s_E1.m_A.x) * s_Ux1 + (s_E2.m_B.y - s_E1.m_A.y) * s_Uy1;
                    const float s_OvStart = std::max(0.0f, std::min(s_TA, s_TB));
                    const float s_OvEnd = std::min(s_L1, std::max(s_TA, s_TB));
                    if (s_OvEnd - s_OvStart < 0.28f) {
                        continue;
                    }

                    const float s_F0 = s_OvStart / s_L1;
                    const float s_F1 = s_OvEnd / s_L1;
                    const SVector3 s_P1A = Lerp3(s_E1.m_A, s_E1.m_B, s_F0);
                    const SVector3 s_P1B = Lerp3(s_E1.m_A, s_E1.m_B, s_F1);

                    SVector3 s_P2A = s_E2.m_A;
                    SVector3 s_P2B = s_E2.m_B;
                    const float s_TDiff = s_TB - s_TA;
                    if (std::fabs(s_TDiff) > 1e-4f) {
                        const float s_G0 = std::clamp((s_OvStart - s_TA) / s_TDiff, 0.0f, 1.0f);
                        const float s_G1 = std::clamp((s_OvEnd - s_TA) / s_TDiff, 0.0f, 1.0f);
                        s_P2A = Lerp3(s_E2.m_A, s_E2.m_B, s_G0);
                        s_P2B = Lerp3(s_E2.m_A, s_E2.m_B, s_G1);
                    }

                    const float s_ZDiff = std::fabs(0.5f * (s_P1A.z + s_P1B.z) - 0.5f * (s_P2A.z + s_P2B.z));
                    if (s_ZDiff > 0.85f) {
                        continue;
                    }

                    const SVector3 s_PA = Lerp3(s_P1A, s_P2A, 0.5f);
                    const SVector3 s_PB = Lerp3(s_P1B, s_P2B, 0.5f);
                    s_StitchedNodePairs.insert(s_NodeKey);
                    s_AllAdjs.push_back({s_E1.m_Node, s_E2.m_Node, s_PA, s_PB, true});
                    s_AllAdjs.push_back({s_E2.m_Node, s_E1.m_Node, s_PB, s_PA, true});
                    ++s_StitchedCount;
                }
            }
        }
    }

    // Build CSR adjacency array (m_Edges) indexed by node.
    std::vector<uint32_t> s_Degree(m_Nodes.size(), 0);
    for (const auto& s_Adj : s_AllAdjs) {
        ++s_Degree[s_Adj.m_FromNode];
    }

    uint32_t s_Offset = 0;
    for (size_t i = 0; i < m_Nodes.size(); ++i) {
        m_Nodes[i].m_FirstEdge = s_Offset;
        m_Nodes[i].m_EdgeCount = 0;
        s_Offset += s_Degree[i];
    }
    m_Edges.resize(s_Offset);

    for (const auto& s_Adj : s_AllAdjs) {
        auto& s_Node = m_Nodes[s_Adj.m_FromNode];
        const auto& s_Dst = m_Nodes[s_Adj.m_ToNode];
        const uint32_t s_Idx = s_Node.m_FirstEdge + s_Node.m_EdgeCount++;

        NavEdge s_Edge{};
        s_Edge.m_ToNode = s_Adj.m_ToNode;
        s_Edge.m_PortalA = s_Adj.m_PortalA;
        s_Edge.m_PortalB = s_Adj.m_PortalB;
        s_Edge.m_PortalMid = Lerp3(s_Adj.m_PortalA, s_Adj.m_PortalB, 0.5f);
        const float s_Dist = std::max(0.05f, Dist3(s_Node.m_Center, s_Dst.m_Center));
        const float s_Mult = 1.0f + 0.15f * static_cast<float>(std::max<uint16_t>(1, s_Dst.m_CostMult) - 1);
        s_Edge.m_Cost = s_Dist * s_Mult;
        s_Edge.m_IsStitched = s_Adj.m_IsStitched;
        m_Edges[s_Idx] = s_Edge;
    }

    // Build spatial hash for fast nearest-node lookup.
    auto* s_Grid = new SpatialHashMap();
    s_Grid->reserve(m_Nodes.size() / 2 + 64);
    for (uint32_t i = 0; i < static_cast<uint32_t>(m_Nodes.size()); ++i) {
        const auto& s_C = m_Nodes[i].m_Center;
        NavCellKeyInternal s_Key{
            static_cast<int32_t>(std::floor(s_C.x / k_NodeGridCell)),
            static_cast<int32_t>(std::floor(s_C.y / k_NodeGridCell)),
            static_cast<int32_t>(std::floor(s_C.z / k_NodeGridCell)),
        };
        (*s_Grid)[s_Key].push_back(i);
    }
    m_SpatialIndex = s_Grid;

    const double s_Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s_Start).count();
    m_Stats.m_LoadedTiles = s_LoadedTiles;
    m_Stats.m_NodeCount = m_Nodes.size();
    m_Stats.m_EdgeCount = m_Edges.size();
    m_Stats.m_StitchedEdges = s_StitchedCount;
    m_Stats.m_BuildMs = s_Ms;

    Logger::Info(
        "[StealthHUD] NavMesh graph built in {:.1f}ms: {} tiles, {} walkable polys, {} edges ({} stitched).",
        s_Ms, s_LoadedTiles, m_Nodes.size(), m_Edges.size(), s_StitchedCount
    );
    return true;
}

void NavPathfinder::SnapshotDynamicObstacles(ZPathfinder* p_Pathfinder, std::vector<NavBlockedOBB>& p_Out) const {
    p_Out.clear();
    if (!p_Pathfinder) {
        return;
    }

    size_t s_Count = 0;
    if (!SafeGetObstacleCount(p_Pathfinder, &s_Count) || s_Count == 0) {
        return;
    }

    p_Out.reserve(std::min<size_t>(s_Count, 512));
    for (size_t i = 0; i < s_Count; ++i) {
        RawObstacleData s_Raw{};
        if (!SafeReadObstacle(p_Pathfinder, i, &s_Raw)) {
            continue;
        }

        // Only treat true physical impassable blockers as hard obstacles (skip soft AI avoidance/social zones).
        const bool s_IsImpassable = (s_Raw.m_Behavior == EPFObstacleBehavior::ePFOB_Impassible)
                                    || (s_Raw.m_Behavior == EPFObstacleBehavior::ePFOB_ImpassibleOrPenalty && (s_Raw.m_BlockerFlags & 1u) != 0);
        if (!s_IsImpassable) {
            continue;
        }

        const SVector3 s_Center(s_Raw.m_Transform.Trans.x, s_Raw.m_Transform.Trans.y, s_Raw.m_Transform.Trans.z);
        const SVector3 s_Half(std::fabs(s_Raw.m_HalfSize.x), std::fabs(s_Raw.m_HalfSize.y), std::fabs(s_Raw.m_HalfSize.z));
        if (!IsFiniteVec3(s_Center) || !IsFiniteVec3(s_Half)) {
            continue;
        }
        // Ignore degenerate or huge world-covering triggers.
        if (s_Half.x < 0.05f || s_Half.y < 0.05f || s_Half.x > 16.0f || s_Half.y > 16.0f || s_Half.z > 16.0f) {
            continue;
        }

        SVector3 s_AX(s_Raw.m_Transform.XAxis.x, s_Raw.m_Transform.XAxis.y, s_Raw.m_Transform.XAxis.z);
        SVector3 s_AY(s_Raw.m_Transform.YAxis.x, s_Raw.m_Transform.YAxis.y, s_Raw.m_Transform.YAxis.z);
        SVector3 s_AZ(s_Raw.m_Transform.ZAxis.x, s_Raw.m_Transform.ZAxis.y, s_Raw.m_Transform.ZAxis.z);
        s_AX.Normalize();
        s_AY.Normalize();
        s_AZ.Normalize();

        const float s_Ex = std::fabs(s_AX.x) * s_Half.x + std::fabs(s_AY.x) * s_Half.y + std::fabs(s_AZ.x) * s_Half.z;
        const float s_Ey = std::fabs(s_AX.y) * s_Half.x + std::fabs(s_AY.y) * s_Half.y + std::fabs(s_AZ.y) * s_Half.z;
        const float s_Ez = std::fabs(s_AX.z) * s_Half.x + std::fabs(s_AY.z) * s_Half.y + std::fabs(s_AZ.z) * s_Half.z;

        NavBlockedOBB s_Obb{};
        s_Obb.m_Center = s_Center;
        s_Obb.m_AxisX = s_AX;
        s_Obb.m_AxisY = s_AY;
        s_Obb.m_AxisZ = s_AZ;
        s_Obb.m_HalfSize = s_Half;
        s_Obb.m_AabbMin = SVector3(s_Center.x - s_Ex, s_Center.y - s_Ey, s_Center.z - s_Ez);
        s_Obb.m_AabbMax = SVector3(s_Center.x + s_Ex, s_Center.y + s_Ey, s_Center.z + s_Ez);
        s_Obb.m_PenaltyMeters = 220.0f;
        s_Obb.m_IsLockedDoor = false;
        p_Out.push_back(s_Obb);
    }
}

bool NavPathfinder::PointInsideOBB(const SVector3& p_Pt, const NavBlockedOBB& p_Obb, float p_Margin) {
    if (p_Pt.x < p_Obb.m_AabbMin.x - p_Margin || p_Pt.x > p_Obb.m_AabbMax.x + p_Margin
        || p_Pt.y < p_Obb.m_AabbMin.y - p_Margin || p_Pt.y > p_Obb.m_AabbMax.y + p_Margin
        || p_Pt.z < p_Obb.m_AabbMin.z - p_Margin || p_Pt.z > p_Obb.m_AabbMax.z + p_Margin) {
        return false;
    }
    const SVector3 s_D = p_Pt - p_Obb.m_Center;
    const float s_Lx = std::fabs(s_D.Dot(p_Obb.m_AxisX));
    const float s_Ly = std::fabs(s_D.Dot(p_Obb.m_AxisY));
    const float s_Lz = std::fabs(s_D.Dot(p_Obb.m_AxisZ));
    return s_Lx <= p_Obb.m_HalfSize.x + p_Margin && s_Ly <= p_Obb.m_HalfSize.y + p_Margin && s_Lz <= p_Obb.m_HalfSize.z + p_Margin;
}

float NavPathfinder::EvaluateEdgeBlockerPenalty(
    const SVector3& p_From,
    const SVector3& p_Mid,
    const SVector3& p_To,
    const std::vector<NavBlockedOBB>& p_Blockers,
    bool& p_OutHitLockedDoor
) {
    p_OutHitLockedDoor = false;
    if (p_Blockers.empty()) {
        return 0.0f;
    }

    const SVector3 s_Q1 = Lerp3(p_From, p_Mid, 0.55f);
    const SVector3 s_Q2 = Lerp3(p_Mid, p_To, 0.45f);
    float s_MaxPenalty = 0.0f;

    for (const auto& s_Obb : p_Blockers) {
        if (PointInsideOBB(p_Mid, s_Obb, 0.06f)
            || PointInsideOBB(s_Q2, s_Obb, 0.04f)
            || PointInsideOBB(s_Q1, s_Obb, 0.04f)
            || PointInsideOBB(p_To, s_Obb, 0.0f)) {
            if (s_Obb.m_PenaltyMeters > s_MaxPenalty) {
                s_MaxPenalty = s_Obb.m_PenaltyMeters;
            }
            if (s_Obb.m_IsLockedDoor) {
                p_OutHitLockedDoor = true;
            }
        }
    }
    return s_MaxPenalty;
}

bool NavPathfinder::PointInPolygon2D(const NavNode& p_Node, float p_X, float p_Y) const {
    bool s_Inside = false;
    const uint32_t s_N = p_Node.m_VertCount;
    const uint32_t s_Base = p_Node.m_FirstVert;
    for (uint32_t i = 0, j = s_N - 1; i < s_N; j = i++) {
        const SVector3& s_Vi = m_AllVerts[s_Base + i];
        const SVector3& s_Vj = m_AllVerts[s_Base + j];
        const bool s_Intersect = ((s_Vi.y > p_Y) != (s_Vj.y > p_Y))
                                 && (p_X < (s_Vj.x - s_Vi.x) * (p_Y - s_Vi.y) / ((s_Vj.y - s_Vi.y) + 1e-7f) + s_Vi.x);
        if (s_Intersect) {
            s_Inside = !s_Inside;
        }
    }
    return s_Inside;
}

int32_t NavPathfinder::FindNearestNode(const SVector3& p_Pos, bool p_IsCollectibleTarget, float p_MaxRadius) const {
    if (m_Nodes.empty() || !m_SpatialIndex) {
        return -1;
    }

    const auto* s_Grid = static_cast<const SpatialHashMap*>(m_SpatialIndex);
    const int32_t s_Cx = static_cast<int32_t>(std::floor(p_Pos.x / k_NodeGridCell));
    const int32_t s_Cy = static_cast<int32_t>(std::floor(p_Pos.y / k_NodeGridCell));
    const int32_t s_Cz = static_cast<int32_t>(std::floor(p_Pos.z / k_NodeGridCell));
    const int32_t s_CellRadius = std::clamp(static_cast<int32_t>(std::ceil(p_MaxRadius / k_NodeGridCell)), 1, 5);

    int32_t s_BestInside = -1;
    float s_BestInsideScore = std::numeric_limits<float>::max();
    int32_t s_BestAny = -1;
    float s_BestAnyScore = p_MaxRadius * p_MaxRadius * 4.0f;

    auto s_EvalNode = [&](uint32_t p_Idx) {
        const auto& s_N = m_Nodes[p_Idx];
        const float s_HorizSq = Dist2DSq(p_Pos, s_N.m_Center);
        const float s_Dz = s_N.m_Center.z - p_Pos.z; // positive = node is ABOVE target

        // Collectibles sit on tables/shelves (0..2.2m above floor): heavily penalize floors ABOVE the collectible.
        float s_ZPenalty = 0.0f;
        if (p_IsCollectibleTarget) {
            if (s_Dz > 0.55f) {
                s_ZPenalty = s_Dz * 8.0f;
            }
            else if (s_Dz < -2.4f) {
                s_ZPenalty = (-s_Dz - 1.0f) * 5.0f;
            }
            else {
                s_ZPenalty = std::fabs(s_Dz) * 1.1f;
            }
        }
        else {
            s_ZPenalty = std::fabs(s_Dz) * 3.8f;
        }

        const float s_Score = s_HorizSq + s_ZPenalty * s_ZPenalty;
        if (s_Score < s_BestAnyScore) {
            s_BestAnyScore = s_Score;
            s_BestAny = static_cast<int32_t>(p_Idx);
        }

        // Exact point-in-polygon match on the right floor wins immediately.
        const float s_MaxInsideDz = p_IsCollectibleTarget ? 2.3f : 1.4f;
        const bool s_FloorOk = p_IsCollectibleTarget ? (s_Dz <= 0.55f && s_Dz >= -s_MaxInsideDz) : (std::fabs(s_Dz) <= s_MaxInsideDz);
        if (s_FloorOk && s_HorizSq <= (s_N.m_Radius + 1.5f) * (s_N.m_Radius + 1.5f) && PointInPolygon2D(s_N, p_Pos.x, p_Pos.y)) {
            const float s_InScore = std::fabs(s_Dz);
            if (s_InScore < s_BestInsideScore) {
                s_BestInsideScore = s_InScore;
                s_BestInside = static_cast<int32_t>(p_Idx);
            }
        }
    };

    for (int32_t dx = -s_CellRadius; dx <= s_CellRadius; ++dx) {
        for (int32_t dy = -s_CellRadius; dy <= s_CellRadius; ++dy) {
            for (int32_t dz = -2; dz <= 2; ++dz) {
                auto s_It = s_Grid->find({s_Cx + dx, s_Cy + dy, s_Cz + dz});
                if (s_It == s_Grid->end()) {
                    continue;
                }
                for (uint32_t s_Idx : s_It->second) {
                    s_EvalNode(s_Idx);
                }
            }
        }
    }

    return (s_BestInside >= 0) ? s_BestInside : s_BestAny;
}

void NavPathfinder::SmoothPathFunnel(
    const SVector3& p_Start,
    const SVector3& p_End,
    const std::vector<std::pair<SVector3, SVector3>>& p_Portals,
    std::vector<SVector3>& p_OutPoints
) {
    p_OutPoints.clear();
    p_OutPoints.push_back(p_Start);

    if (p_Portals.empty()) {
        if (Dist3(p_Start, p_End) > 0.1f) {
            p_OutPoints.push_back(p_End);
        }
        return;
    }

    // Build portal list with start and end degenerate portals.
    std::vector<SVector3> s_Lefts;
    std::vector<SVector3> s_Rights;
    s_Lefts.reserve(p_Portals.size() + 2);
    s_Rights.reserve(p_Portals.size() + 2);

    s_Lefts.push_back(p_Start);
    s_Rights.push_back(p_Start);
    for (const auto& [s_L, s_R] : p_Portals) {
        // Inset portal slightly inward so the GPS ribbon hugs hallway centers instead of scraping wall corners.
        const float s_Width = Dist3(s_L, s_R);
        if (s_Width > 0.70f) {
            const float s_Inset = std::min(0.24f / s_Width, 0.28f);
            s_Lefts.push_back(Lerp3(s_L, s_R, s_Inset));
            s_Rights.push_back(Lerp3(s_R, s_L, s_Inset));
        }
        else {
            const SVector3 s_Mid = Lerp3(s_L, s_R, 0.5f);
            s_Lefts.push_back(s_Mid);
            s_Rights.push_back(s_Mid);
        }
    }
    s_Lefts.push_back(p_End);
    s_Rights.push_back(p_End);

    const size_t s_Count = s_Lefts.size();
    struct FunnelCorner {
        SVector3 m_Pos;
        size_t m_PortalIdx;
    };
    std::vector<FunnelCorner> s_Corners;
    s_Corners.reserve(16);
    s_Corners.push_back({p_Start, 0});

    SVector3 s_Apex = s_Lefts[0];
    SVector3 s_PortalLeft = s_Lefts[0];
    SVector3 s_PortalRight = s_Rights[0];
    size_t s_ApexIdx = 0;
    size_t s_LeftIdx = 0;
    size_t s_RightIdx = 0;

    for (size_t i = 1; i < s_Count; ++i) {
        const SVector3& s_Left = s_Lefts[i];
        const SVector3& s_Right = s_Rights[i];

        // Right-handed XY plane (+Z up): TriArea2D(apex, b, c) > 0 means c is counter-clockwise (to the LEFT) of b.
        // Update right side of funnel (moves counter-clockwise toward left).
        if (TriArea2D(s_Apex, s_PortalRight, s_Right) >= 0.0f) {
            if (AlmostEqual2D(s_Apex, s_PortalRight) || TriArea2D(s_Apex, s_PortalLeft, s_Right) < 0.0f) {
                s_PortalRight = s_Right;
                s_RightIdx = i;
            }
            else {
                // Right crossed over left -> commit left vertex as new apex.
                if (Dist3(s_Corners.back().m_Pos, s_PortalLeft) > 0.12f) {
                    s_Corners.push_back({s_PortalLeft, s_LeftIdx});
                }
                s_Apex = s_PortalLeft;
                s_ApexIdx = s_LeftIdx;
                s_PortalLeft = s_Apex;
                s_PortalRight = s_Apex;
                s_LeftIdx = s_ApexIdx;
                s_RightIdx = s_ApexIdx;
                i = s_ApexIdx;
                continue;
            }
        }

        // Update left side of funnel (moves clockwise toward right).
        if (TriArea2D(s_Apex, s_PortalLeft, s_Left) <= 0.0f) {
            if (AlmostEqual2D(s_Apex, s_PortalLeft) || TriArea2D(s_Apex, s_PortalRight, s_Left) > 0.0f) {
                s_PortalLeft = s_Left;
                s_LeftIdx = i;
            }
            else {
                // Left crossed over right -> commit right vertex as new apex.
                if (Dist3(s_Corners.back().m_Pos, s_PortalRight) > 0.12f) {
                    s_Corners.push_back({s_PortalRight, s_RightIdx});
                }
                s_Apex = s_PortalRight;
                s_ApexIdx = s_RightIdx;
                s_PortalLeft = s_Apex;
                s_PortalRight = s_Apex;
                s_LeftIdx = s_ApexIdx;
                s_RightIdx = s_ApexIdx;
                i = s_ApexIdx;
                continue;
            }
        }
    }

    if (Dist3(s_Corners.back().m_Pos, p_End) > 0.10f) {
        s_Corners.push_back({p_End, s_Count - 1});
    }
    else {
        s_Corners.back().m_PortalIdx = s_Count - 1;
    }

    // Re-sample exact 3D elevation along every intermediate traversed NavMesh portal between funnel corners
    // so straight runs across flat lobbies + staircases bend cleanly at the exact bottom/top step edges.
    p_OutPoints.clear();
    p_OutPoints.push_back(s_Corners.front().m_Pos);

    for (size_t c = 0; c + 1 < s_Corners.size(); ++c) {
        const SVector3& s_P0 = s_Corners[c].m_Pos;
        const SVector3& s_P1 = s_Corners[c + 1].m_Pos;
        const size_t s_Idx0 = s_Corners[c].m_PortalIdx;
        const size_t s_Idx1 = s_Corners[c + 1].m_PortalIdx;

        const float s_Dx = s_P1.x - s_P0.x;
        const float s_Dy = s_P1.y - s_P0.y;
        const float s_Seg2DSq = s_Dx * s_Dx + s_Dy * s_Dy;

        if (s_Seg2DSq > 0.04f && s_Idx1 > s_Idx0 + 1) {
            std::vector<std::pair<float, SVector3>> s_Crossings;
            s_Crossings.reserve(s_Idx1 - s_Idx0);

            for (size_t k = s_Idx0 + 1; k < s_Idx1; ++k) {
                const SVector3& s_L = s_Lefts[k];
                const SVector3& s_R = s_Rights[k];
                const float s_Ex = s_R.x - s_L.x;
                const float s_Ey = s_R.y - s_L.y;
                const float s_Denom = s_Dx * s_Ey - s_Dy * s_Ex;

                float s_T = -1.0f;
                float s_Z = s_L.z;
                if (std::fabs(s_Denom) > 1e-5f) {
                    const float s_Wx = s_L.x - s_P0.x;
                    const float s_Wy = s_L.y - s_P0.y;
                    s_T = (s_Wx * s_Ey - s_Wy * s_Ex) / s_Denom;
                    const float s_U = std::clamp((s_Wx * s_Dy - s_Wy * s_Dx) / s_Denom, 0.0f, 1.0f);
                    s_Z = s_L.z + (s_R.z - s_L.z) * s_U;
                }
                else {
                    const SVector3 s_Mid = Lerp3(s_L, s_R, 0.5f);
                    s_T = ((s_Mid.x - s_P0.x) * s_Dx + (s_Mid.y - s_P0.y) * s_Dy) / s_Seg2DSq;
                    s_Z = s_Mid.z;
                }

                if (s_T > 0.015f && s_T < 0.985f) {
                    s_Crossings.emplace_back(s_T, SVector3(s_P0.x + s_Dx * s_T, s_P0.y + s_Dy * s_T, s_Z));
                }
            }

            std::stable_sort(s_Crossings.begin(), s_Crossings.end(), [](const auto& a, const auto& b) {
                return a.first < b.first;
            });

            for (const auto& [s_T, s_Pt] : s_Crossings) {
                (void)s_T;
                const SVector3& s_Prev = p_OutPoints.back();
                const bool s_CloseToPrev = Dist3(s_Prev, s_Pt) < 0.22f && std::fabs(s_Prev.z - s_Pt.z) < 0.07f;
                const bool s_CloseToEnd = Dist3(s_Pt, s_P1) < 0.22f && std::fabs(s_Pt.z - s_P1.z) < 0.07f;
                if (!s_CloseToPrev && !s_CloseToEnd) {
                    p_OutPoints.push_back(s_Pt);
                }
            }
        }

        if (Dist3(p_OutPoints.back(), s_P1) > 0.12f) {
            p_OutPoints.push_back(s_P1);
        }
    }
}

NavPathResult NavPathfinder::ComputePath(
    ZPathfinder* p_Pathfinder,
    const SVector3& p_StartPos,
    const SVector3& p_GoalPos,
    bool p_AvoidDynamicObstacles,
    const std::vector<NavBlockedOBB>& p_ExtraBlockers
) const {
    NavPathResult s_Result{};
    s_Result.m_GoalPos = p_GoalPos;

    if (m_Nodes.empty() || !IsFiniteVec3(p_StartPos) || !IsFiniteVec3(p_GoalPos)) {
        return s_Result;
    }

    const int32_t s_StartNode = FindNearestNode(p_StartPos, false, 10.0f);
    if (s_StartNode < 0) {
        return s_Result;
    }

    const int32_t s_GoalNode = FindNearestNode(p_GoalPos, true, 14.0f);

    std::vector<NavBlockedOBB> s_Blockers;
    if (p_AvoidDynamicObstacles) {
        if (p_Pathfinder) {
            SnapshotDynamicObstacles(p_Pathfinder, s_Blockers);
        }
        if (!p_ExtraBlockers.empty()) {
            s_Blockers.insert(s_Blockers.end(), p_ExtraBlockers.begin(), p_ExtraBlockers.end());
        }
    }

    const uint32_t s_N = static_cast<uint32_t>(m_Nodes.size());
    constexpr float k_Inf = std::numeric_limits<float>::infinity();
    std::vector<float> s_G(s_N, k_Inf);
    std::vector<int32_t> s_PrevNode(s_N, -1);
    std::vector<int32_t> s_PrevEdge(s_N, -1);
    std::vector<uint8_t> s_PrevBlocked(s_N, 0);
    std::vector<uint8_t> s_Closed(s_N, 0);

    struct PQItem {
        float f;
        uint32_t node;
        bool operator>(const PQItem& o) const noexcept {
            return f > o.f;
        }
    };
    std::priority_queue<PQItem, std::vector<PQItem>, std::greater<PQItem>> s_Open;

    const SVector3 s_HeurGoal = (s_GoalNode >= 0) ? m_Nodes[s_GoalNode].m_Center : p_GoalPos;
    auto s_Heuristic = [&](uint32_t p_Node) -> float {
        const SVector3& s_C = m_Nodes[p_Node].m_Center;
        const float dx = s_C.x - s_HeurGoal.x;
        const float dy = s_C.y - s_HeurGoal.y;
        const float dz = (s_C.z - s_HeurGoal.z) * 1.4f;
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    };

    s_G[s_StartNode] = 0.0f;
    s_Open.push({s_Heuristic(static_cast<uint32_t>(s_StartNode)), static_cast<uint32_t>(s_StartNode)});

    bool s_ReachedGoal = false;
    uint32_t s_BestPartialNode = static_cast<uint32_t>(s_StartNode);
    float s_BestPartialDist = Dist3(m_Nodes[s_StartNode].m_Center, p_GoalPos);
    size_t s_Expansions = 0;

    while (!s_Open.empty() && s_Expansions < k_MaxAStarExpansions) {
        const auto s_Cur = s_Open.top();
        s_Open.pop();
        if (s_Closed[s_Cur.node]) {
            continue;
        }
        s_Closed[s_Cur.node] = 1;
        ++s_Expansions;

        // Only prefer unblocked nodes as partial-path fallback endpoints.
        if (s_G[s_Cur.node] < 140.0f) {
            const float s_DistToGoal = Dist3(m_Nodes[s_Cur.node].m_Center, p_GoalPos);
            if (s_DistToGoal < s_BestPartialDist) {
                s_BestPartialDist = s_DistToGoal;
                s_BestPartialNode = s_Cur.node;
            }
        }

        if (s_GoalNode >= 0 && static_cast<int32_t>(s_Cur.node) == s_GoalNode) {
            s_ReachedGoal = true;
            break;
        }

        const auto& s_Node = m_Nodes[s_Cur.node];
        for (uint32_t ei = 0; ei < s_Node.m_EdgeCount; ++ei) {
            const uint32_t s_EdgeIdx = s_Node.m_FirstEdge + ei;
            const auto& s_Edge = m_Edges[s_EdgeIdx];
            if (s_Closed[s_Edge.m_ToNode]) {
                continue;
            }

            // Apply high soft penalty to locked doors & dynamic blockers so open routes always win,
            // while still finding the locked door cleanly when no unlocked route exists.
            float s_Penalty = 0.0f;
            bool s_HitDoor = false;
            if (!s_Blockers.empty() && static_cast<int32_t>(s_Edge.m_ToNode) != s_GoalNode) {
                s_Penalty = EvaluateEdgeBlockerPenalty(
                    s_Node.m_Center, s_Edge.m_PortalMid, m_Nodes[s_Edge.m_ToNode].m_Center, s_Blockers, s_HitDoor
                );
            }

            const float s_TentG = s_G[s_Cur.node] + s_Edge.m_Cost + s_Penalty;
            if (s_TentG < s_G[s_Edge.m_ToNode]) {
                s_G[s_Edge.m_ToNode] = s_TentG;
                s_PrevNode[s_Edge.m_ToNode] = static_cast<int32_t>(s_Cur.node);
                s_PrevEdge[s_Edge.m_ToNode] = static_cast<int32_t>(s_EdgeIdx);
                s_PrevBlocked[s_Edge.m_ToNode] = (s_Penalty > 0.0f) ? (s_HitDoor ? 2 : 1) : 0;
                s_Open.push({s_TentG + s_Heuristic(s_Edge.m_ToNode), s_Edge.m_ToNode});
            }
        }
    }

    const uint32_t s_EndNode = s_ReachedGoal ? static_cast<uint32_t>(s_GoalNode) : s_BestPartialNode;

    // Reconstruct traversed node & edge sequence.
    std::vector<uint32_t> s_NodeSeq;
    std::vector<uint32_t> s_EdgeSeq;
    for (int32_t cur = static_cast<int32_t>(s_EndNode); cur >= 0; cur = s_PrevNode[cur]) {
        s_NodeSeq.push_back(static_cast<uint32_t>(cur));
        if (s_PrevEdge[cur] >= 0) {
            s_EdgeSeq.push_back(static_cast<uint32_t>(s_PrevEdge[cur]));
        }
        if (cur == s_StartNode) {
            break;
        }
    }
    std::reverse(s_NodeSeq.begin(), s_NodeSeq.end());
    std::reverse(s_EdgeSeq.begin(), s_EdgeSeq.end());

    // Build consistently oriented (Left, Right) portals for the Funnel smoother & locate first blocked edge if any.
    std::vector<std::pair<SVector3, SVector3>> s_Portals;
    s_Portals.reserve(s_EdgeSeq.size());
    size_t s_FirstBlockedStep = static_cast<size_t>(-1);
    for (size_t i = 0; i < s_EdgeSeq.size(); ++i) {
        if (s_FirstBlockedStep == static_cast<size_t>(-1) && s_PrevBlocked[s_NodeSeq[i + 1]] != 0) {
            s_FirstBlockedStep = i;
        }

        const auto& s_Edge = m_Edges[s_EdgeSeq[i]];
        const SVector3& s_FromCenter = m_Nodes[s_NodeSeq[i]].m_Center;
        const SVector3& s_ToCenter = m_Nodes[s_NodeSeq[i + 1]].m_Center;

        SVector3 s_Left = s_Edge.m_PortalA;
        SVector3 s_Right = s_Edge.m_PortalB;

        // Orient so s_Left is on the LEFT and s_Right is on the RIGHT when looking from s_FromCenter -> s_ToCenter.
        const SVector3 s_Dir = s_ToCenter - s_FromCenter;
        const SVector3 s_Mid = s_Edge.m_PortalMid;
        const float s_CrossA = s_Dir.x * (s_Left.y - s_Mid.y) - s_Dir.y * (s_Left.x - s_Mid.x);
        if (s_CrossA < 0.0f) {
            std::swap(s_Left, s_Right);
        }
        s_Portals.emplace_back(s_Left, s_Right);
    }

    const auto& s_StartPoly = m_Nodes[s_StartNode];
    const float s_StartZ = std::clamp(p_StartPos.z, s_StartPoly.m_MinZ - 0.15f, s_StartPoly.m_MaxZ + 0.15f);
    const SVector3 s_StartGround(p_StartPos.x, p_StartPos.y, s_StartZ);
    SVector3 s_EndGround = m_Nodes[s_EndNode].m_Center;
    if (s_ReachedGoal && PointInPolygon2D(m_Nodes[s_EndNode], p_GoalPos.x, p_GoalPos.y)) {
        const auto& s_EndPoly = m_Nodes[s_EndNode];
        const float s_EndZ = std::clamp(p_GoalPos.z, s_EndPoly.m_MinZ, s_EndPoly.m_MaxZ);
        s_EndGround = SVector3(p_GoalPos.x, p_GoalPos.y, s_EndZ);
    }

    auto s_BuildLiftedPoints = [](const std::vector<SVector3>& p_Raw, std::vector<SVector3>& p_Out, float& p_OutLen) {
        p_Out.clear();
        p_Out.reserve(p_Raw.size() * 2);
        p_OutLen = 0.0f;
        for (size_t i = 0; i < p_Raw.size(); ++i) {
            SVector3 s_P = p_Raw[i];
            s_P.z += k_FloorLiftZ;
            if (i > 0) {
                const SVector3 s_Prev = p_Out.back();
                const float s_SegLen = Dist3(s_Prev, s_P);
                p_OutLen += s_SegLen;
                if (s_SegLen > 2.4f) {
                    const int s_Steps = std::min(16, static_cast<int>(std::ceil(s_SegLen / 1.8f)));
                    for (int s = 1; s < s_Steps; ++s) {
                        const float t = static_cast<float>(s) / static_cast<float>(s_Steps);
                        p_Out.push_back(Lerp3(s_Prev, s_P, t));
                    }
                }
            }
            p_Out.push_back(s_P);
        }
    };

    float s_TotalLen = 0.0f;
    if (s_FirstBlockedStep != static_cast<size_t>(-1)) {
        s_Result.m_CrossedLockedDoor = true;
        const SVector3 s_BlockPt = m_Edges[s_EdgeSeq[s_FirstBlockedStep]].m_PortalMid;

        std::vector<std::pair<SVector3, SVector3>> s_PrefixPortals(
            s_Portals.begin(), s_Portals.begin() + static_cast<ptrdiff_t>(s_FirstBlockedStep)
        );
        std::vector<SVector3> s_RawPrefix;
        SmoothPathFunnel(s_StartGround, s_BlockPt, s_PrefixPortals, s_RawPrefix);
        float s_PrefixLen = 0.0f;
        s_BuildLiftedPoints(s_RawPrefix, s_Result.m_Points, s_PrefixLen);

        std::vector<std::pair<SVector3, SVector3>> s_TailPortals;
        if (s_FirstBlockedStep + 1 < s_Portals.size()) {
            s_TailPortals.assign(
                s_Portals.begin() + static_cast<ptrdiff_t>(s_FirstBlockedStep + 1), s_Portals.end()
            );
        }
        std::vector<SVector3> s_RawTail;
        SmoothPathFunnel(s_BlockPt, s_EndGround, s_TailPortals, s_RawTail);
        float s_TailLen = 0.0f;
        s_BuildLiftedPoints(s_RawTail, s_Result.m_LockedTailPoints, s_TailLen);
        s_TotalLen = s_PrefixLen + s_TailLen;
    }
    else {
        std::vector<SVector3> s_RawSmooth;
        SmoothPathFunnel(s_StartGround, s_EndGround, s_Portals, s_RawSmooth);
        s_BuildLiftedPoints(s_RawSmooth, s_Result.m_Points, s_TotalLen);
    }

    const float s_Gap = Dist3(s_EndGround, p_GoalPos);
    s_Result.m_Valid = !s_Result.m_Points.empty();
    s_Result.m_IsPartial = !s_ReachedGoal || s_Gap > 3.5f;
    s_Result.m_PathLengthMeters = s_TotalLen;
    s_Result.m_RemainingGapMeters = s_Gap;
    return s_Result;
}
