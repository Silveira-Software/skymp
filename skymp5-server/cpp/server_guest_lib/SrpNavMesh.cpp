#include "SrpNavMesh.h"

#include "libespm/BrowserInfo.h"
#include "libespm/CombineBrowser.h"
#include "libespm/RecordFlags.h"
#include "libespm/RecordHeaderAccess.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace {
constexpr float kCell = 4096.f;
constexpr float kBucket = 512.f;
constexpr uint16_t kFlagWater = 0x0200;
constexpr uint32_t kNoTri = std::numeric_limits<uint32_t>::max();
using V3 = std::array<float, 3>;

uint64_t CellKey(uint32_t w, int16_t gx, int16_t gy)
{
  return (uint64_t(w) << 32) | (uint64_t(uint16_t(gx)) << 16) |
    uint64_t(uint16_t(gy));
}

uint64_t BucketKey(int32_t bx, int32_t by)
{
  return (uint64_t(uint32_t(bx)) << 32) | uint64_t(uint32_t(by));
}

int32_t BucketOf(float v)
{
  return int32_t(std::floor(v / kBucket));
}

int16_t CellOf(float v)
{
  const float c = std::floor(v / kCell);
  return int16_t(std::clamp(c, -32000.f, 32000.f));
}

float Cross2(float ax, float ay, float bx, float by)
{
  return ax * by - ay * bx;
}

// Mononen: área com sinal trocado (positivo = c à direita de a->b).
float TriArea2(const V3& a, const V3& b, const V3& c)
{
  return -Cross2(b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]);
}

bool VEqual(const V3& a, const V3& b)
{
  const float dx = a[0] - b[0], dy = a[1] - b[1];
  return dx * dx + dy * dy < 1e-4f;
}

float Dist3(const V3& a, const V3& b)
{
  const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

template <class T>
T ReadAt(const char* data, uint32_t size, uint64_t off)
{
  if (off + sizeof(T) > size)
    throw std::runtime_error("navmesh: truncated NVNM");
  T v;
  std::memcpy(&v, data + off, sizeof(T));
  return v;
}

double MsSince(std::chrono::steady_clock::time_point t0)
{
  return std::chrono::duration<double, std::milli>(
           std::chrono::steady_clock::now() - t0)
    .count();
}

// Varre os campos do NAVM e chama f(data, size) no NVNM.
void ForNvnm(const espm::RecordHeader* rec,
             const std::function<void(const char*, uint32_t)>& f)
{
  espm::CompressedFieldsCache cache; // local: não engorda o cache do servidor
  bool done = false;
  espm::RecordHeaderAccess::IterateFields(
    rec,
    [&](const char* type, uint32_t size, const char* data) {
      if (done || std::memcmp(type, "NVNM", 4) != 0)
        return;
      done = true;
      f(data, size);
    },
    cache);
}
}

struct SrpNavMesh::Impl
{
  struct RecRef
  {
    const espm::RecordHeader* rec = nullptr;
    uint8_t fileIdx = 0;
    uint32_t formId = 0;
  };
  struct Tri
  {
    uint32_t v[3];
    int32_t nb[3]; // >=0 triângulo global; -1 nada; <=-2 link -(nb+2)
    uint16_t flags;
  };
  struct Mesh
  {
    uint32_t formId = 0;
    uint32_t triBase = 0, triCount = 0;
  };
  struct World
  {
    bool exterior = true;
    std::unordered_map<uint64_t, std::vector<uint32_t>> buckets;
  };
  struct Hit
  {
    V3 p;
    uint32_t tri = kNoTri;
  };

  const espm::CombineBrowser* br = nullptr;
  uint32_t maxTriangles = 0;
  bool indexed = false;
  std::unordered_map<uint64_t, std::vector<RecRef>> index;
  std::unordered_map<uint32_t, uint64_t> cellOfMesh;
  std::unordered_set<uint32_t> exteriorWorlds;
  std::unordered_set<uint64_t> loadedCells;
  std::unordered_map<uint32_t, uint32_t> meshByFormId;
  std::vector<Mesh> meshes;
  std::vector<V3> verts;
  std::vector<Tri> tris;
  std::vector<RawLink> links;
  std::unordered_map<uint32_t, World> worlds;
  SrpNavStats st;

  void EnsureIndex()
  {
    if (indexed)
      return;
    indexed = true;
    st.indexed = true;
    if (!br)
      return;
    const auto t0 = std::chrono::steady_clock::now();
    const auto perFile = br->GetRecordsByType("NAVM");
    std::unordered_set<uint32_t> seen;
    for (size_t i = perFile.size(); i-- > 0;) {
      const espm::BrowserInfo info(br, uint8_t(i));
      for (const auto* rec : *perFile[i]) {
        const uint32_t formId = info.ToGlobalId(rec->GetId());
        if (!seen.insert(formId).second)
          continue; // o último arquivo da ordem vence
        if (rec->GetFlags() & espm::RecordFlags::Deleted)
          continue;
        try {
          bool ok = false;
          uint64_t key = 0;
          uint32_t world = 0;
          ForNvnm(rec, [&](const char* d, uint32_t size) {
            if (ReadAt<uint32_t>(d, size, 0) != 12)
              return; // versão do Skyrim
            const uint32_t rawWorld = ReadAt<uint32_t>(d, size, 8);
            if (rawWorld) {
              world = info.ToGlobalId(rawWorld);
              key = CellKey(world, ReadAt<int16_t>(d, size, 14),
                            ReadAt<int16_t>(d, size, 12));
            } else {
              key =
                CellKey(info.ToGlobalId(ReadAt<uint32_t>(d, size, 12)), 0, 0);
            }
            ok = true;
          });
          if (!ok) {
            ++st.badMeshes;
            continue;
          }
          if (world)
            exteriorWorlds.insert(world);
          index[key].push_back({ rec, uint8_t(i), formId });
          cellOfMesh[formId] = key;
          ++st.indexedMeshes;
        } catch (const std::exception&) {
          ++st.badMeshes;
        }
      }
    }
    st.indexedCells = uint32_t(index.size());
    st.indexMs = MsSince(t0);
  }

  bool IsExterior(uint32_t world)
  {
    auto w = worlds.find(world);
    if (w != worlds.end())
      return w->second.exterior;
    return exteriorWorlds.count(world) > 0;
  }

  bool AddMeshInternal(uint32_t world, bool exterior, uint32_t formId,
                       const std::vector<V3>& v, const std::vector<RawTri>& t,
                       const std::vector<RawLink>& l)
  {
    for (const auto& tri : t) {
      for (int k = 0; k < 3; ++k) {
        if (tri.v[k] < 0 || size_t(tri.v[k]) >= v.size())
          return false;
        const bool linked = tri.flags & (1 << k);
        if (linked ? (tri.edge[k] < 0 || size_t(tri.edge[k]) >= l.size())
                   : (tri.edge[k] < -1 || tri.edge[k] >= int(t.size())))
          return false;
      }
    }
    const uint32_t vbase = uint32_t(verts.size());
    const uint32_t tbase = uint32_t(tris.size());
    const uint32_t lbase = uint32_t(links.size());
    verts.insert(verts.end(), v.begin(), v.end());
    links.insert(links.end(), l.begin(), l.end());
    World& w = worlds[world];
    w.exterior = exterior;
    for (const auto& raw : t) {
      Tri tri{};
      tri.flags = raw.flags;
      for (int k = 0; k < 3; ++k) {
        tri.v[k] = vbase + uint32_t(raw.v[k]);
        if (raw.flags & (1 << k))
          tri.nb[k] = -(int32_t(lbase + uint32_t(raw.edge[k])) + 2);
        else
          tri.nb[k] = raw.edge[k] >= 0 ? int32_t(tbase + raw.edge[k]) : -1;
      }
      const uint32_t id = uint32_t(tris.size());
      tris.push_back(tri);
      float x0 = verts[tri.v[0]][0], x1 = x0, y0 = verts[tri.v[0]][1], y1 = y0;
      for (int k = 1; k < 3; ++k) {
        x0 = std::min(x0, verts[tri.v[k]][0]);
        x1 = std::max(x1, verts[tri.v[k]][0]);
        y0 = std::min(y0, verts[tri.v[k]][1]);
        y1 = std::max(y1, verts[tri.v[k]][1]);
      }
      for (int32_t bx = BucketOf(x0); bx <= BucketOf(x1); ++bx)
        for (int32_t by = BucketOf(y0); by <= BucketOf(y1); ++by)
          w.buckets[BucketKey(bx, by)].push_back(id);
    }
    meshByFormId[formId] = uint32_t(meshes.size());
    meshes.push_back({ formId, tbase, uint32_t(t.size()) });
    return true;
  }

  // false = teto de triângulos (a célula fica para depois)
  bool LoadCell(uint64_t key)
  {
    if (loadedCells.count(key))
      return true;
    EnsureIndex();
    auto it = index.find(key);
    if (it == index.end()) {
      loadedCells.insert(key);
      return true;
    }
    if (tris.size() >= maxTriangles) {
      ++st.budgetHits;
      return false;
    }
    loadedCells.insert(key);
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t world = uint32_t(key >> 32);
    const bool exterior = exteriorWorlds.count(world) > 0;
    for (const auto& r : it->second) {
      if (meshByFormId.count(r.formId))
        continue;
      const espm::BrowserInfo info(br, r.fileIdx);
      std::vector<V3> v;
      std::vector<RawTri> t;
      std::vector<RawLink> l;
      try {
        ForNvnm(r.rec, [&](const char* d, uint32_t size) {
          uint64_t p = 16;
          const int32_t nv = ReadAt<int32_t>(d, size, p);
          p += 4;
          if (nv < 0 || uint64_t(nv) * 12 > size)
            throw std::runtime_error("navmesh: bad vertex count");
          v.resize(size_t(nv));
          for (auto& x : v) {
            for (int k = 0; k < 3; ++k)
              x[k] = ReadAt<float>(d, size, p + 4 * k);
            p += 12;
          }
          const int32_t nt = ReadAt<int32_t>(d, size, p);
          p += 4;
          if (nt < 0 || uint64_t(nt) * 16 > size)
            throw std::runtime_error("navmesh: bad triangle count");
          t.resize(size_t(nt));
          for (auto& x : t) {
            for (int k = 0; k < 3; ++k) {
              x.v[k] = ReadAt<int16_t>(d, size, p + 2 * k);
              x.edge[k] = ReadAt<int16_t>(d, size, p + 6 + 2 * k);
            }
            x.flags = ReadAt<uint16_t>(d, size, p + 12);
            p += 16;
          }
          const int32_t ne = ReadAt<int32_t>(d, size, p);
          p += 4;
          if (ne < 0 || uint64_t(ne) * 10 > size)
            throw std::runtime_error("navmesh: bad link count");
          l.resize(size_t(ne));
          for (auto& x : l) {
            x.meshFormId = info.ToGlobalId(ReadAt<uint32_t>(d, size, p + 4));
            x.tri = ReadAt<uint16_t>(d, size, p + 8);
            p += 10;
          }
        });
      } catch (const std::exception&) {
        ++st.badMeshes;
        continue;
      }
      if (!AddMeshInternal(world, exterior, r.formId, v, t, l))
        ++st.badMeshes;
    }
    st.loadMs += MsSince(t0);
    return true;
  }

  void EnsureAround(uint32_t world, float x, float y, int radiusCells)
  {
    EnsureIndex();
    if (!IsExterior(world)) {
      LoadCell(CellKey(world, 0, 0));
      return;
    }
    const int16_t cx = CellOf(x), cy = CellOf(y);
    for (int dx = -radiusCells; dx <= radiusCells; ++dx)
      for (int dy = -radiusCells; dy <= radiusCells; ++dy)
        LoadCell(CellKey(world, int16_t(cx + dx), int16_t(cy + dy)));
  }

  const std::vector<uint32_t>* Bucket(uint32_t world, int32_t bx, int32_t by)
  {
    auto w = worlds.find(world);
    if (w == worlds.end())
      return nullptr;
    auto b = w->second.buckets.find(BucketKey(bx, by));
    return b == w->second.buckets.end() ? nullptr : &b->second;
  }

  // Coordenadas baricêntricas de (x, y) no triângulo (no plano).
  bool Bary(uint32_t t, float x, float y, float& u, float& v, float& w)
  {
    const V3& a = verts[tris[t].v[0]];
    const V3& b = verts[tris[t].v[1]];
    const V3& c = verts[tris[t].v[2]];
    const float area =
      Cross2(b[0] - a[0], b[1] - a[1], c[0] - a[0], c[1] - a[1]);
    if (std::fabs(area) < 1e-3f)
      return false;
    u = Cross2(b[0] - x, b[1] - y, c[0] - x, c[1] - y) / area;
    v = Cross2(c[0] - x, c[1] - y, a[0] - x, a[1] - y) / area;
    w = 1.f - u - v;
    return true;
  }

  float ZAt(uint32_t t, float u, float v, float w)
  {
    return u * verts[tris[t].v[0]][2] + v * verts[tris[t].v[1]][2] +
      w * verts[tris[t].v[2]][2];
  }

  std::optional<SrpNavZResult> Locate(uint32_t world, float x, float y,
                                      float zHint, float maxDz)
  {
    const auto* b = Bucket(world, BucketOf(x), BucketOf(y));
    if (!b)
      return std::nullopt;
    constexpr float kEps = -1e-4f;
    std::optional<SrpNavZResult> best;
    float bestDz = maxDz;
    for (uint32_t t : *b) {
      float u, v, w;
      if (!Bary(t, x, y, u, v, w) || u < kEps || v < kEps || w < kEps)
        continue;
      const float z = ZAt(t, u, v, w);
      const float dz = std::fabs(z - zHint);
      if (dz <= bestDz) {
        bestDz = dz;
        best = SrpNavZResult{ z, t };
      }
    }
    return best;
  }

  // Ponto do triângulo mais perto de (x, y) no plano, com a altura dele.
  V3 ClosestOnTri(uint32_t t, float x, float y)
  {
    float u, v, w;
    if (Bary(t, x, y, u, v, w) && u >= 0 && v >= 0 && w >= 0)
      return { x, y, ZAt(t, u, v, w) };
    V3 best{ 0, 0, 0 };
    float bestD = std::numeric_limits<float>::max();
    for (int k = 0; k < 3; ++k) {
      const V3& a = verts[tris[t].v[k]];
      const V3& b = verts[tris[t].v[(k + 1) % 3]];
      const float ex = b[0] - a[0], ey = b[1] - a[1];
      const float len2 = ex * ex + ey * ey;
      float s = len2 > 0 ? ((x - a[0]) * ex + (y - a[1]) * ey) / len2 : 0.f;
      s = std::clamp(s, 0.f, 1.f);
      const V3 q{ a[0] + ex * s, a[1] + ey * s, a[2] + (b[2] - a[2]) * s };
      const float d = (q[0] - x) * (q[0] - x) + (q[1] - y) * (q[1] - y);
      if (d < bestD) {
        bestD = d;
        best = q;
      }
    }
    return best;
  }

  std::optional<Hit> NearestHit(uint32_t world, const V3& p, float radius)
  {
    if (IsExterior(world)) {
      for (int16_t cx = CellOf(p[0] - radius); cx <= CellOf(p[0] + radius);
           ++cx)
        for (int16_t cy = CellOf(p[1] - radius); cy <= CellOf(p[1] + radius);
             ++cy)
          LoadCell(CellKey(world, cx, cy));
    } else {
      LoadCell(CellKey(world, 0, 0));
    }
    std::unordered_set<uint32_t> seen;
    std::optional<Hit> best;
    float bestScore = std::numeric_limits<float>::max();
    for (int32_t bx = BucketOf(p[0] - radius); bx <= BucketOf(p[0] + radius);
         ++bx)
      for (int32_t by = BucketOf(p[1] - radius); by <= BucketOf(p[1] + radius);
           ++by) {
        const auto* b = Bucket(world, bx, by);
        if (!b)
          continue;
        for (uint32_t t : *b) {
          if (!seen.insert(t).second)
            continue;
          const V3 q = ClosestOnTri(t, p[0], p[1]);
          const float d2 =
            (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]);
          if (d2 > radius * radius)
            continue;
          const float dz = q[2] - p[2];
          const float score = d2 + dz * dz;
          if (score < bestScore) {
            bestScore = score;
            best = Hit{ q, t };
          }
        }
      }
    return best;
  }

  // Vizinho do triângulo t pela aresta k (carrega a célula do vizinho de
  // outro navmesh, se ainda houver carga sobrando nesta busca).
  int64_t Neighbor(uint32_t t, int k, int& loadsLeft)
  {
    const int32_t nb = tris[t].nb[k];
    if (nb >= 0)
      return nb;
    if (nb == -1)
      return -1;
    const RawLink l = links[size_t(-(nb + 2))];
    auto m = meshByFormId.find(l.meshFormId);
    if (m == meshByFormId.end()) {
      auto c = cellOfMesh.find(l.meshFormId);
      if (c == cellOfMesh.end()) {
        tris[t].nb[k] = -1;
        return -1;
      }
      if (loadsLeft <= 0 || loadedCells.count(c->second))
        return -1;
      --loadsLeft;
      LoadCell(c->second);
      m = meshByFormId.find(l.meshFormId);
      if (m == meshByFormId.end())
        return -1;
    }
    const Mesh& mesh = meshes[m->second];
    if (l.tri >= mesh.triCount) {
      tris[t].nb[k] = -1;
      return -1;
    }
    const uint32_t r = mesh.triBase + l.tri;
    tris[t].nb[k] = int32_t(r);
    return r;
  }

  SrpNavPathResult FindPath(uint32_t world, const V3& from, const V3& to,
                            uint32_t maxExpand)
  {
    ++st.pathCalls;
    SrpNavPathResult res;
    EnsureAround(world, from[0], from[1], 1);
    EnsureAround(world, to[0], to[1], 1);

    V3 sp;
    uint32_t stri;
    if (auto s = Locate(world, from[0], from[1], from[2], 400.f)) {
      sp = { from[0], from[1], s->z };
      stri = s->tri;
    } else if (auto n = NearestHit(world, from, 256.f)) {
      sp = n->p;
      stri = n->tri;
    } else {
      return res;
    }
    res.found = true;

    V3 gp = to;
    uint32_t gtri = kNoTri;
    if (auto g = Locate(world, to[0], to[1], to[2], 200.f)) {
      gp = { to[0], to[1], g->z };
      gtri = g->tri;
      res.goalOnMesh = true;
    } else if (auto n = NearestHit(world, to, 1024.f)) {
      gp = n->p;
      gtri = n->tri;
    }

    if (stri == gtri) {
      res.complete = true;
      res.points = { sp, gp };
      return res;
    }

    struct Node
    {
      float g = 0;
      uint32_t parent = kNoTri;
      int8_t edge = -1;
      bool closed = false;
      V3 pos{ 0, 0, 0 };
    };
    std::unordered_map<uint32_t, Node> nodes;
    using QE = std::pair<float, uint32_t>;
    std::priority_queue<QE, std::vector<QE>, std::greater<QE>> open;
    nodes[stri] = Node{ 0.f, kNoTri, -1, false, sp };
    open.push({ Dist3(sp, gp), stri });
    uint32_t best = stri;
    float bestH = Dist3(sp, gp);
    bool reached = false;
    int loadsLeft = 16;
    uint32_t expanded = 0;
    while (!open.empty() && expanded < maxExpand) {
      const uint32_t cur = open.top().second;
      open.pop();
      Node& n = nodes[cur];
      if (n.closed)
        continue;
      n.closed = true;
      ++expanded;
      const float h = Dist3(n.pos, gp);
      if (h < bestH) {
        bestH = h;
        best = cur;
      }
      if (cur == gtri) {
        best = cur;
        reached = true;
        break;
      }
      const float curG = n.g;
      const V3 curPos = n.pos;
      for (int k = 0; k < 3; ++k) {
        const int64_t nb = Neighbor(cur, k, loadsLeft);
        if (nb < 0)
          continue;
        const V3& a = verts[tris[cur].v[k]];
        const V3& b = verts[tris[cur].v[(k + 1) % 3]];
        const V3 mid{ (a[0] + b[0]) / 2, (a[1] + b[1]) / 2,
                      (a[2] + b[2]) / 2 };
        const float mult = (tris[size_t(nb)].flags & kFlagWater) ? 3.f : 1.f;
        const float ng = curG + Dist3(curPos, mid) * mult;
        auto it = nodes.find(uint32_t(nb));
        if (it != nodes.end() && (it->second.closed || it->second.g <= ng))
          continue;
        nodes[uint32_t(nb)] = Node{ ng, cur, int8_t(k), false, mid };
        open.push({ ng + Dist3(mid, gp), uint32_t(nb) });
      }
    }
    res.expanded = expanded;
    st.pathExpanded += expanded;
    res.complete = reached;
    const V3 ep = reached ? gp : ClosestOnTri(best, gp[0], gp[1]);

    // corredor de triângulos -> portais (esquerda/direita de quem atravessa)
    std::vector<std::pair<uint32_t, int8_t>> chain; // (pai, aresta do pai)
    for (uint32_t t = best; nodes[t].parent != kNoTri; t = nodes[t].parent)
      chain.push_back({ nodes[t].parent, nodes[t].edge });
    std::reverse(chain.begin(), chain.end());
    std::vector<std::pair<V3, V3>> portals; // (esquerda, direita)
    portals.push_back({ sp, sp });
    for (const auto& [p, k] : chain) {
      const V3& v0 = verts[tris[p].v[0]];
      const V3& v1 = verts[tris[p].v[1]];
      const V3& v2 = verts[tris[p].v[2]];
      const bool ccw =
        Cross2(v1[0] - v0[0], v1[1] - v0[1], v2[0] - v0[0], v2[1] - v0[1]) > 0;
      const V3& a = verts[tris[p].v[k]];
      const V3& b = verts[tris[p].v[(k + 1) % 3]];
      portals.push_back(ccw ? std::make_pair(b, a) : std::make_pair(a, b));
    }
    portals.push_back({ ep, ep });

    // puxar o fio (funnel)
    std::vector<V3> pts{ sp };
    V3 apex = portals[0].first, left = portals[0].first,
       right = portals[0].second;
    size_t apexIdx = 0, leftIdx = 0, rightIdx = 0;
    for (size_t i = 1; i < portals.size(); ++i) {
      const V3& L = portals[i].first;
      const V3& R = portals[i].second;
      if (TriArea2(apex, right, R) <= 0.f) {
        if (VEqual(apex, right) || TriArea2(apex, left, R) > 0.f) {
          right = R;
          rightIdx = i;
        } else {
          pts.push_back(left);
          apex = left;
          apexIdx = leftIdx;
          right = left = apex;
          rightIdx = leftIdx = apexIdx;
          i = apexIdx;
          continue;
        }
      }
      if (TriArea2(apex, left, L) >= 0.f) {
        if (VEqual(apex, left) || TriArea2(apex, right, L) < 0.f) {
          left = L;
          leftIdx = i;
        } else {
          pts.push_back(right);
          apex = right;
          apexIdx = rightIdx;
          left = right = apex;
          leftIdx = rightIdx = apexIdx;
          i = apexIdx;
          continue;
        }
      }
    }
    pts.push_back(ep);
    for (const auto& q : pts)
      if (res.points.empty() || !VEqual(res.points.back(), q))
        res.points.push_back(q);
    if (res.points.size() == 1)
      res.points.push_back(res.points[0]);
    return res;
  }
};

SrpNavMesh::SrpNavMesh(const espm::CombineBrowser* browser,
                       uint32_t maxTriangles)
  : pImpl(new Impl)
{
  pImpl->br = browser;
  pImpl->maxTriangles = maxTriangles;
}

SrpNavMesh::~SrpNavMesh() = default;

void SrpNavMesh::EnsureIndex()
{
  pImpl->EnsureIndex();
}

std::optional<SrpNavZResult> SrpNavMesh::NavZ(uint32_t worldOrCell, float x,
                                              float y, float zHint,
                                              float maxDz)
{
  ++pImpl->st.zCalls;
  pImpl->EnsureAround(worldOrCell, x, y, 1);
  return pImpl->Locate(worldOrCell, x, y, zHint, maxDz);
}

std::optional<std::array<float, 3>> SrpNavMesh::Nearest(
  uint32_t worldOrCell, const std::array<float, 3>& p, float radius)
{
  pImpl->EnsureIndex();
  auto h = pImpl->NearestHit(worldOrCell, p, radius);
  if (!h)
    return std::nullopt;
  return h->p;
}

SrpNavPathResult SrpNavMesh::FindPath(uint32_t worldOrCell,
                                      const std::array<float, 3>& from,
                                      const std::array<float, 3>& to,
                                      uint32_t maxExpand)
{
  return pImpl->FindPath(worldOrCell, from, to, maxExpand);
}

SrpNavStats SrpNavMesh::GetStats() const
{
  SrpNavStats s = pImpl->st;
  s.loadedCells = uint32_t(pImpl->loadedCells.size());
  s.loadedMeshes = uint32_t(pImpl->meshes.size());
  s.triangles = uint32_t(pImpl->tris.size());
  s.vertices = uint32_t(pImpl->verts.size());
  s.maxTriangles = pImpl->maxTriangles;
  uint64_t bytes = pImpl->verts.capacity() * sizeof(V3) +
    pImpl->tris.capacity() * sizeof(Impl::Tri) +
    pImpl->links.capacity() * sizeof(RawLink) +
    pImpl->meshes.capacity() * sizeof(Impl::Mesh);
  for (const auto& [_, w] : pImpl->worlds)
    for (const auto& [__, b] : w.buckets)
      bytes += b.capacity() * sizeof(uint32_t) + 48;
  s.bytes = bytes;
  return s;
}

void SrpNavMesh::AddMesh(uint32_t worldOrCell, bool exterior, int16_t gx,
                         int16_t gy, uint32_t formId,
                         const std::vector<std::array<float, 3>>& verts,
                         const std::vector<RawTri>& tris,
                         const std::vector<RawLink>& links)
{
  pImpl->EnsureIndex();
  const uint64_t key =
    exterior ? CellKey(worldOrCell, gx, gy) : CellKey(worldOrCell, 0, 0);
  pImpl->loadedCells.insert(key);
  pImpl->cellOfMesh[formId] = key;
  if (exterior)
    pImpl->exteriorWorlds.insert(worldOrCell);
  if (!pImpl->AddMeshInternal(worldOrCell, exterior, formId, verts, tris,
                              links))
    throw std::runtime_error("SrpNavMesh::AddMesh: malha inválida");
}
