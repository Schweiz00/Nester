// Katmanlı grafik yerleşimi (Sugiyama yöntemi): döngü kenarları ayrılır, düğümler katmanlara konur, uzun kenarlar ara
// noktalara bölünür, kesişmeler azaltılır, yatay konumlar Brandes-Köpf yöntemiyle bulunur; çizgiler katman aralarındaki
// şeritlerden köşeli geçer.
#include "nester/graph.h"

namespace nester {
using namespace x86;

namespace {

struct Layouter {
  Graph& G;
  const LayoutOptions& o;
  struct V {
    int node = -1;  // gerçek düğüm; -1: ara nokta
    int edge = -1;
    int layer = 0, pos = 0;
    float w = 0, x = 0;  // x: orta
    std::vector<int> up, down;
    int beside = -1;  // aynı katmanda yanında durması istenen köşe
  };
  std::vector<V> v;
  std::vector<std::vector<int>> layers;
  std::vector<std::vector<int>> chain;  // kenar -> üzerindeki köşeler, yukarıdan aşağı

  Layouter(Graph& g, const LayoutOptions& op) : G(g), o(op) {}

  void backEdges() {
    const int n = (int)G.nodes.size();
    std::vector<std::vector<int>> out((size_t)n);
    for (size_t i = 0; i < G.edges.size(); i++) out[(size_t)G.edges[i].from].push_back((int)i);
    std::vector<u8> st((size_t)n, 0);
    std::vector<int> post;
    std::vector<int> indeg((size_t)n, 0);
    for (auto& e : G.edges)
      if (e.from != e.to) indeg[(size_t)e.to]++;
    std::vector<int> roots;
    if (n) roots.push_back(0);
    for (int i = 1; i < n; i++)
      if (!indeg[(size_t)i]) roots.push_back(i);
    for (int i = 1; i < n; i++) roots.push_back(i);
    for (int r : roots) {
      if (st[(size_t)r]) continue;
      std::vector<std::pair<int, size_t>> s{{r, 0}};
      st[(size_t)r] = 1;
      while (!s.empty()) {
        auto& [x, k] = s.back();
        if (k < out[(size_t)x].size()) {
          GEdge& e = G.edges[(size_t)out[(size_t)x][k++]];
          if (e.to == x || st[(size_t)e.to] == 1) e.back = true;
          else if (!st[(size_t)e.to]) st[(size_t)e.to] = 1, s.push_back({e.to, 0});
        } else {
          st[(size_t)x] = 2, post.push_back(x);
          s.pop_back();
        }
      }
    }
    // En uzun yola göre katman
    std::vector<int> ly((size_t)n, 0);
    for (size_t i = post.size(); i--;)
      for (int e : out[(size_t)post[i]])
        if (!G.edges[(size_t)e].back) ly[(size_t)G.edges[(size_t)e].to] = std::max(ly[(size_t)G.edges[(size_t)e].to], ly[(size_t)post[i]] + 1);
    // Girişi olmayan öteki kökler hedeflerinin hemen üstüne iner
    for (int r : post) {
      if (r == 0 || indeg[(size_t)r]) continue;
      int lo = INT_MAX;
      for (int e : out[(size_t)r])
        if (!G.edges[(size_t)e].back) lo = std::min(lo, ly[(size_t)G.edges[(size_t)e].to]);
      if (lo != INT_MAX) ly[(size_t)r] = std::max(ly[(size_t)r], lo - 1);
    }
    for (int i = 0; i < n; i++) G.nodes[(size_t)i].layer = ly[(size_t)i];
  }

  int add(int layer, int node, int edge, float w) {
    V q;
    q.layer = layer, q.node = node, q.edge = edge, q.w = w;
    v.push_back(std::move(q));
    return (int)v.size() - 1;
  }
  void link(int a, int b) { v[(size_t)a].down.push_back(b), v[(size_t)b].up.push_back(a); }

  void build() {
    const int n = (int)G.nodes.size();
    for (int i = 0; i < n; i++) add(G.nodes[(size_t)i].layer, i, -1, G.nodes[(size_t)i].w);
    chain.resize(G.edges.size());
    for (size_t i = 0; i < G.edges.size(); i++) {
      const GEdge& e = G.edges[i];
      const int a = G.nodes[(size_t)e.from].layer, b = G.nodes[(size_t)e.to].layer;
      auto& c = chain[i];
      if (!e.back) {
        c.push_back(e.from);
        for (int l = a + 1; l < b; l++) c.push_back(add(l, -1, (int)i, 2));
        c.push_back(e.to);
        for (size_t k = 0; k + 1 < c.size(); k++) link(c[k], c[k + 1]);
      } else {  // yukarı dönen çizgi: hedefin katmanından kaynağın katmanına kadar yandan geçer
        for (int l = b; l <= a; l++) c.push_back(add(l, -1, (int)i, 2));
        for (size_t k = 0; k + 1 < c.size(); k++) link(c[k], c[k + 1]);
        v[(size_t)c.front()].beside = e.to;
        v[(size_t)c.back()].beside = e.from;
      }
    }
    int top = 0;
    for (auto& x : v) top = std::max(top, x.layer);
    layers.assign((size_t)top + 1, {});
    // İlk sıra: girişten derinlemesine
    std::vector<u8> seen(v.size(), 0);
    std::vector<int> st;
    auto go = [&](int r) {
      st.push_back(r);
      while (!st.empty()) {
        const int x = st.back();
        st.pop_back();
        if (seen[(size_t)x]) continue;
        seen[(size_t)x] = 1;
        layers[(size_t)v[(size_t)x].layer].push_back(x);
        for (size_t k = v[(size_t)x].down.size(); k--;) st.push_back(v[(size_t)x].down[k]);
      }
    };
    if (n) go(0);
    for (int i = 1; i < n; i++)
      if (v[(size_t)i].up.empty()) go(i);
    for (size_t i = 0; i < v.size(); i++)
      if (!seen[i]) go((int)i);
    number();
  }
  void number() {
    for (auto& l : layers)
      for (size_t i = 0; i < l.size(); i++) v[(size_t)l[i]].pos = (int)i;
  }

  long long crossings() const {
    long long c = 0;
    std::vector<int> tree;
    for (size_t l = 0; l + 1 < layers.size(); l++) {
      std::vector<int> seq;
      for (int a : layers[l]) {
        std::vector<int> p;
        for (int b : v[(size_t)a].down) p.push_back(v[(size_t)b].pos);
        std::sort(p.begin(), p.end());
        seq.insert(seq.end(), p.begin(), p.end());
      }
      const size_t m = layers[l + 1].size();
      tree.assign(m + 1, 0);
      long long done = 0;
      for (int x : seq) {
        long long le = 0;
        for (int i = x + 1; i > 0; i -= i & -i) le += tree[(size_t)i];
        c += done - le, done++;
        for (size_t i = (size_t)x + 1; i <= m; i += i & (0 - i)) tree[i]++;
      }
    }
    return c;
  }
  void order() {
    auto best = layers;
    long long bc = crossings();
    int stale = 0;
    for (int it = 0; it < o.sweeps && bc && stale < 4; it++) {
      const bool down = !(it & 1);
      for (size_t q = 0; q < layers.size(); q++) {
        auto& l = layers[down ? q : layers.size() - 1 - q];
        std::vector<std::pair<double, int>> key;
        for (int a : l) {
          const V& x = v[(size_t)a];
          const auto& nb = down ? x.up : x.down;
          double s = 0;
          size_t c = nb.size();
          for (int b : nb) s += v[(size_t)b].pos;
          if (!c && x.beside >= 0) s = v[(size_t)x.beside].pos + 0.4, c = 1;  // döngü çizgisi düğümünün yanında kalsın
          key.push_back({c ? s / (double)c : (double)x.pos, a});
        }
        std::stable_sort(key.begin(), key.end(), [](auto& a, auto& b) { return a.first < b.first; });
        for (size_t i = 0; i < l.size(); i++) l[i] = key[i].second, v[(size_t)l[i]].pos = (int)i;
      }
      if (v.size() < 1500) transpose();
      const long long c = crossings();
      if (c < bc) bc = c, best = layers, stale = 0;
      else stale++;
    }
    layers = std::move(best);
    number();
  }
  // Komşu iki köşenin yerini değiştirmek kesişmeyi azaltıyorsa değiştirir
  int pairCross(int a, int b) const {
    int c = 0;
    for (const auto m : {&V::up, &V::down})
      for (int x : v[(size_t)a].*m)
        for (int y : v[(size_t)b].*m) c += v[(size_t)x].pos > v[(size_t)y].pos;
    return c;
  }
  void transpose() {
    for (int g = 0; g < 4; g++) {
      bool ch = false;
      for (auto& l : layers)
        for (size_t i = 0; i + 1 < l.size(); i++)
          if (pairCross(l[i], l[i + 1]) > pairCross(l[i + 1], l[i])) {
            std::swap(l[i], l[i + 1]);
            v[(size_t)l[i]].pos = (int)i, v[(size_t)l[i + 1]].pos = (int)i + 1;
            ch = true;
          }
      if (!ch) break;
    }
  }

  // ---- yatay konumlar (Brandes-Köpf) ----
  std::set<std::pair<int, int>> conflict;
  bool inner(int a, int b) const { return v[(size_t)a].node < 0 && v[(size_t)b].node < 0; }
  void conflicts() {
    for (size_t l = 0; l + 1 < layers.size(); l++) {
      const auto &up = layers[l], &lo = layers[l + 1];
      size_t k0 = 0, scan = 0;
      for (size_t i = 0; i < lo.size(); i++) {
        int k1 = -1;
        for (int u : v[(size_t)lo[i]].up)
          if (inner(u, lo[i])) k1 = v[(size_t)u].pos;
        if (k1 < 0 && i + 1 < lo.size()) continue;
        const size_t kk = k1 < 0 ? up.size() : (size_t)k1;
        for (; scan <= i; scan++)
          for (int u : v[(size_t)lo[scan]].up)
            if (const size_t p = (size_t)v[(size_t)u].pos; (p < k0 || p > kk) && !inner(u, lo[scan])) conflict.insert({u, lo[scan]});
        k0 = kk;
      }
    }
  }
  std::vector<float> align(bool down, bool left) {
    const size_t n = v.size();
    std::vector<int> root(n), next(n);
    for (size_t i = 0; i < n; i++) root[i] = next[i] = (int)i;
    auto P = [&](int a) { return left ? v[(size_t)a].pos : (int)layers[(size_t)v[(size_t)a].layer].size() - 1 - v[(size_t)a].pos; };
    for (size_t q = 1; q < layers.size(); q++) {
      const auto& l = layers[down ? q : layers.size() - 1 - q];
      int r = -1;
      for (size_t i = 0; i < l.size(); i++) {
        const int a = l[left ? i : l.size() - 1 - i];
        auto nb = down ? v[(size_t)a].up : v[(size_t)a].down;
        if (nb.empty()) continue;
        std::sort(nb.begin(), nb.end(), [&](int x, int y) { return P(x) < P(y); });
        for (size_t m = (nb.size() - 1) / 2; m <= nb.size() / 2 && next[(size_t)a] == a; m++) {
          const int u = nb[m];
          if (conflict.count(down ? std::pair{u, a} : std::pair{a, u}) || P(u) <= r) continue;
          next[(size_t)u] = a;
          root[(size_t)a] = root[(size_t)u];
          next[(size_t)a] = root[(size_t)a];
          r = P(u);
        }
      }
    }
    // Hizalanan köşeler tek blok olur; bloklar birbirine en az aralıkla dizilir
    struct Arc {
      int to;
      float sep;
    };
    std::vector<std::vector<Arc>> out(n), in(n);
    std::vector<int> deg(n, 0);
    for (auto& l : layers)
      for (size_t i = 0; i + 1 < l.size(); i++) {
        const int a = l[left ? i : l.size() - 1 - i], b = l[left ? i + 1 : l.size() - 2 - i];
        const float sep = (v[(size_t)a].w + v[(size_t)b].w) / 2 + (v[(size_t)a].node < 0 && v[(size_t)b].node < 0 ? o.track : o.gapX);
        out[(size_t)root[(size_t)a]].push_back({root[(size_t)b], sep});
        in[(size_t)root[(size_t)b]].push_back({root[(size_t)a], sep});
        deg[(size_t)root[(size_t)b]]++;
      }
    std::vector<int> topo;
    for (size_t i = 0; i < n; i++)
      if (root[i] == (int)i && !deg[i]) topo.push_back((int)i);
    std::vector<float> x(n, 0);
    for (size_t i = 0; i < topo.size(); i++)
      for (auto& e : out[(size_t)topo[i]]) {
        x[(size_t)e.to] = std::max(x[(size_t)e.to], x[(size_t)topo[i]] + e.sep);
        if (!--deg[(size_t)e.to]) topo.push_back(e.to);
      }
    for (size_t i = topo.size(); i--;) {
      float m = FLT_MAX;
      for (auto& e : out[(size_t)topo[i]]) m = std::min(m, x[(size_t)e.to] - e.sep);
      if (m != FLT_MAX) x[(size_t)topo[i]] = std::max(x[(size_t)topo[i]], m);
    }
    for (size_t i = 0; i < n; i++) x[i] = x[(size_t)root[i]];
    if (!left)
      for (float& q : x) q = -q;
    return x;
  }
  void place() {
    conflicts();
    std::array<std::vector<float>, 4> xs;
    float bestW = FLT_MAX;
    int best = 0;
    std::array<float, 4> lo{}, hi{};
    for (int k = 0; k < 4; k++) {
      xs[(size_t)k] = align(!(k & 2), !(k & 1));
      lo[(size_t)k] = FLT_MAX, hi[(size_t)k] = -FLT_MAX;
      for (size_t i = 0; i < v.size(); i++) lo[(size_t)k] = std::min(lo[(size_t)k], xs[(size_t)k][i] - v[i].w / 2), hi[(size_t)k] = std::max(hi[(size_t)k], xs[(size_t)k][i] + v[i].w / 2);
      if (hi[(size_t)k] - lo[(size_t)k] < bestW) bestW = hi[(size_t)k] - lo[(size_t)k], best = k;
    }
    for (int k = 0; k < 4; k++) {
      const float d = k & 1 ? hi[(size_t)best] - hi[(size_t)k] : lo[(size_t)best] - lo[(size_t)k];
      for (float& q : xs[(size_t)k]) q += d;
    }
    for (size_t i = 0; i < v.size(); i++) {
      std::array<float, 4> q{xs[0][i], xs[1][i], xs[2][i], xs[3][i]};
      std::sort(q.begin(), q.end());
      v[i].x = (q[1] + q[2]) / 2;
    }
    // Yuvarlama ve ortalama sonrası çakışma kalmasın
    for (auto& l : layers)
      for (size_t i = 1; i < l.size(); i++) {
        const V &a = v[(size_t)l[i - 1]], &b = v[(size_t)l[i]];
        const float sep = (a.w + b.w) / 2 + (a.node < 0 && b.node < 0 ? std::min(o.track, 6.0f) : std::min(o.gapX, 12.0f));
        if (b.x - a.x < sep) v[(size_t)l[i]].x = a.x + sep;
      }
    float m = FLT_MAX;
    for (auto& x : v) m = std::min(m, x.x - x.w / 2);
    for (auto& x : v) x.x -= m;
  }

  // ---- çizgiler ----
  struct Seg {
    int gap;  // gap g: katman g-1 ile g arası
    float a, b;
    int track = 0;
  };
  void route() {
    const size_t L = layers.size();
    const size_t E = G.edges.size();
    // Bağlantı noktaları
    std::vector<float> outP(E), inP(E);
    std::vector<std::vector<int>> outs(G.nodes.size()), ins(G.nodes.size());
    auto after = [&](size_t e) { return G.edges[e].back ? chain[e].back() : chain[e][1]; };
    auto before = [&](size_t e) { return G.edges[e].back ? chain[e].front() : chain[e][chain[e].size() - 2]; };
    for (size_t e = 0; e < E; e++) outs[(size_t)G.edges[e].from].push_back((int)e), ins[(size_t)G.edges[e].to].push_back((int)e);
    auto spread = [&](std::vector<int>& es, int node, std::vector<float>& P, bool out) {
      if (es.empty()) return;
      const V& me = v[(size_t)node];
      const float lo = me.x - me.w / 2 + 8, hi = me.x + me.w / 2 - 8;
      auto want = [&](int e) {
        const V& q = v[(size_t)(out ? after((size_t)e) : before((size_t)e))];
        if (q.node >= 0 && !G.edges[(size_t)e].back) {  // iki kutu üst üste geliyorsa düz inilsin
          const float l2 = std::max(lo, q.x - q.w / 2 + 8), h2 = std::min(hi, q.x + q.w / 2 - 8);
          if (l2 <= h2) return std::clamp((me.x + q.x) / 2, l2, h2);
        }
        return std::clamp(q.x, std::min(lo, hi), std::max(lo, hi));
      };
      std::stable_sort(es.begin(), es.end(), [&](int a, int b) { return v[(size_t)(out ? after((size_t)a) : before((size_t)a))].x < v[(size_t)(out ? after((size_t)b) : before((size_t)b))].x; });
      const float room = std::max(hi - lo, 0.0f), gap = es.size() > 1 ? std::min(12.0f, room / (float)(es.size() - 1)) : 0;
      std::vector<float> x;
      for (int e : es) x.push_back(want(e));
      for (size_t i = 1; i < x.size(); i++) x[i] = std::max(x[i], x[i - 1] + gap);
      if (x.back() > hi) {
        x.back() = std::max(hi, lo);
        for (size_t i = x.size() - 1; i--;) x[i] = std::min(x[i], x[i + 1] - gap);
      }
      for (size_t i = 0; i < es.size(); i++) P[(size_t)es[i]] = x[i];
    };
    for (size_t i = 0; i < G.nodes.size(); i++) spread(outs[i], (int)i, outP, true), spread(ins[i], (int)i, inP, false);
    // Yatay parçalar
    struct Path {
      std::vector<int> seg;
    };
    std::vector<Seg> segs;
    std::vector<Path> path(E);
    for (size_t e = 0; e < E; e++) {
      const auto& c = chain[e];
      auto put = [&](int gap, float a, float b) {
        segs.push_back({gap, a, b});
        path[e].seg.push_back((int)segs.size() - 1);
      };
      if (!G.edges[e].back) {
        for (size_t k = 0; k + 1 < c.size(); k++) {
          const float a = k ? v[(size_t)c[k]].x : outP[e], b = k + 2 < c.size() ? v[(size_t)c[k + 1]].x : inP[e];
          put(v[(size_t)c[k + 1]].layer, a, b);
        }
      } else {
        put(v[(size_t)c.back()].layer + 1, outP[e], v[(size_t)c.back()].x);
        for (size_t k = c.size() - 1; k > 0; k--) put(v[(size_t)c[k]].layer, v[(size_t)c[k]].x, v[(size_t)c[k - 1]].x);
        put(v[(size_t)c.front()].layer, v[(size_t)c.front()].x, inP[e]);
      }
    }
    // Şeritler: sağa gidenlerde soldaki, sola gidenlerde sağdaki daha aşağıdan geçer (kesişmesinler)
    std::vector<std::vector<int>> by(L + 1);
    for (size_t i = 0; i < segs.size(); i++)
      if (std::abs(segs[i].a - segs[i].b) > 0.6f) by[(size_t)segs[i].gap].push_back((int)i);
    std::vector<int> tracks(L + 1, 0);
    for (size_t g = 0; g <= L; g++) {
      auto& q = by[g];
      std::stable_sort(q.begin(), q.end(), [&](int x, int y) {
        const Seg &a = segs[(size_t)x], &b = segs[(size_t)y];
        const bool ra = a.b > a.a, rb = b.b > b.a;
        if (ra != rb) return ra > rb;
        return ra ? a.a > b.a : a.a < b.a;
      });
      for (size_t i = 0; i < q.size(); i++) {
        Seg& s = segs[(size_t)q[i]];
        const float lo = std::min(s.a, s.b) - 4, hi = std::max(s.a, s.b) + 4;
        std::set<int> used;
        for (size_t j = 0; j < i; j++) {
          const Seg& t = segs[(size_t)q[j]];
          if (std::min(t.a, t.b) < hi && lo < std::max(t.a, t.b)) used.insert(t.track);
        }
        s.track = used.empty() ? 0 : *used.rbegin() + 1;
        if (s.track > 60)  // çok kalabalık aralık: ilk boş şerit
          for (s.track = 0; used.count(s.track); s.track++) {}
        tracks[g] = std::max(tracks[g], s.track + 1);
      }
    }
    // Düşey konumlar
    std::vector<float> top(L + 1), gapTop(L + 1), hgt(L, 0);
    for (auto& x : v)
      if (x.node >= 0) hgt[(size_t)x.layer] = std::max(hgt[(size_t)x.layer], G.nodes[(size_t)x.node].h);
    float y = 0;
    for (size_t l = 0; l <= L; l++) {
      gapTop[l] = y;
      const bool edgeGap = (l == 0 || l == L) && !tracks[l];
      const float h = edgeGap ? 0 : 2 * o.gapY + (float)std::max(tracks[l] - 1, 0) * o.track;
      y += h, top[l] = y;
      if (l < L) y += hgt[l];
    }
    for (auto& x : v)
      if (x.node >= 0) {
        GNode& n = G.nodes[(size_t)x.node];
        n.x = x.x - n.w / 2, n.y = top[(size_t)x.layer];
      }
    auto lane = [&](const Seg& s) { return gapTop[(size_t)s.gap] + o.gapY + (float)s.track * o.track; };
    for (size_t e = 0; e < E; e++) {
      auto& pts = G.edges[e].pts;
      pts.clear();
      const GNode &a = G.nodes[(size_t)G.edges[e].from], &b = G.nodes[(size_t)G.edges[e].to];
      auto push = [&](float x, float yy) {
        if (pts.size() >= 2) {  // aynı doğrultudaki ara nokta atılır
          auto &p = pts[pts.size() - 1], &q = pts[pts.size() - 2];
          if ((std::abs(p[0] - x) < 0.6f && std::abs(q[0] - x) < 0.6f) || (std::abs(p[1] - yy) < 0.1f && std::abs(q[1] - yy) < 0.1f)) {
            p = {x, yy};
            return;
          }
        }
        pts.push_back({x, yy});
      };
      push(outP[e], a.y + a.h);
      for (int k : path[e].seg) {
        const Seg& s = segs[(size_t)k];
        if (std::abs(s.a - s.b) <= 0.6f) continue;
        push(s.a, lane(s)), push(s.b, lane(s));
      }
      push(inP[e], b.y);
    }
    G.height = y;
    G.width = 0;
    for (auto& x : v) G.width = std::max(G.width, x.x + x.w / 2);
    for (auto& e : G.edges)
      for (auto& p : e.pts) G.width = std::max(G.width, p[0]);
  }

  void run() {
    if (G.nodes.empty()) return;
    if (o.horizontal)
      for (auto& n : G.nodes) std::swap(n.w, n.h);
    backEdges();
    build();
    order();
    place();
    route();
    if (o.horizontal) {
      for (auto& n : G.nodes) std::swap(n.w, n.h), std::swap(n.x, n.y);
      for (auto& e : G.edges)
        for (auto& p : e.pts) std::swap(p[0], p[1]);
      std::swap(G.width, G.height);
    }
  }
};
}  // namespace

void layoutGraph(Graph& g, const LayoutOptions& o) {
  for (auto& e : g.edges) e.back = false, e.pts.clear();
  Layouter(g, o).run();
}

FlowInfo flowInfo(const Function& f) {
  FlowInfo r;
  const size_t n = f.blocks.size();
  r.idom.assign(n, -1), r.loopDepth.assign(n, 0), r.loopHead.assign(n, -1);
  if (!n) return r;
  std::vector<int> post, num(n, -1);
  std::vector<u8> seen(n, 0);
  std::vector<std::pair<u32, size_t>> st{{0, 0}};
  seen[0] = 1;
  while (!st.empty()) {
    auto& [b, k] = st.back();
    if (k < f.blocks[b].succ.size()) {
      const u32 s = f.blocks[b].succ[k++];
      if (!seen[s]) seen[s] = 1, st.push_back({s, 0});
    } else {
      num[b] = (int)post.size(), post.push_back((int)b);
      st.pop_back();
    }
  }
  r.idom[0] = 0;
  for (bool ch = true; ch;) {
    ch = false;
    for (size_t i = post.size(); i--;) {
      const int b = post[i];
      if (!b) continue;
      int d = -1;
      for (u32 p : f.blocks[(size_t)b].pred) {
        if (num[p] < 0 || r.idom[p] < 0) continue;
        if (d < 0) { d = (int)p; continue; }
        int a = (int)p;
        while (a != d) {
          while (num[(size_t)a] < num[(size_t)d]) a = r.idom[(size_t)a];
          while (num[(size_t)d] < num[(size_t)a]) d = r.idom[(size_t)d];
        }
      }
      if (d != r.idom[(size_t)b]) r.idom[(size_t)b] = d, ch = true;
    }
  }
  r.idom[0] = -1;
  auto dominates = [&](int a, int b) {
    while (b >= 0 && b != a) b = r.idom[(size_t)b];
    return b == a;
  };
  // Doğal döngüler: başı arkadaki kenarın kaynağına egemen olanlar
  std::map<int, std::set<int>> loops;
  for (size_t i = post.size(); i--;)
    for (u32 s : f.blocks[(size_t)post[i]].succ)
      if (dominates((int)s, post[i])) {
        auto& body = loops[(int)s];
        body.insert((int)s);
        std::vector<int> w{post[i]};
        while (!w.empty()) {
          const int b = w.back();
          w.pop_back();
          if (!body.insert(b).second) continue;
          for (u32 p : f.blocks[(size_t)b].pred)
            if (num[p] >= 0) w.push_back((int)p);
        }
      }
  r.loops = (int)loops.size();
  std::vector<size_t> size(n, SIZE_MAX);
  for (auto& [h, body] : loops)
    for (int b : body) {
      r.loopDepth[(size_t)b]++;
      if (body.size() < size[(size_t)b]) size[(size_t)b] = body.size(), r.loopHead[(size_t)b] = h;
    }
  return r;
}

FlowGraph flowGraph(const Program& p, const Function& f, float charW, float lineH, size_t maxLines) {
  FlowGraph r;
  const FormatOptions fo = p.formatOptions();
  auto count = [](const std::string& s) {
    size_t n = 0;
    for (char c : s) n += (c & 0xC0) != 0x80;
    return n;
  };
  for (const Block& b : f.blocks) {
    std::vector<std::string> t;
    Insn in;
    size_t wide = 12;
    for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next()) {
      if (maxLines && t.size() >= maxLines) {
        t.push_back(std::format("... {} komut daha", b.insns - (u32)t.size()));
        break;
      }
      t.push_back(std::format("{:X}  {}", a, format(in, fo)));
      for (auto& q : p.remarks(a, a + 1)) t.back() += "  ; " + q.text;
      wide = std::max(wide, count(t.back()));
    }
    GNode n;
    n.w = (float)wide * charW + 16, n.h = (float)t.size() * lineH + 12;
    r.g.nodes.push_back(n);
    r.text.push_back(std::move(t));
  }
  for (size_t i = 0; i < f.blocks.size(); i++) {
    const auto& s = f.blocks[i].succ;
    bool sw = false;
    for (auto& w : f.switches) sw |= w.jump >= f.blocks[i].start && w.jump < f.blocks[i].end;
    for (size_t k = 0; k < s.size(); k++) {
      GEdge e;
      e.from = (int)i, e.to = (int)s[k];
      e.kind = sw ? 3 : s.size() == 2 ? (k ? 2 : 1) : 0;
      r.g.edges.push_back(e);
    }
  }
  layoutGraph(r.g);
  return r;
}

std::string flowSvg(const Program& p, const Function& f) {
  const FlowGraph r = flowGraph(p, f, 7.25f, 15.0f);
  const FlowInfo fi = flowInfo(f);
  auto esc = [](const std::string& s) {
    std::string t;
    for (char c : s) {
      if (c == '&') t += "&amp;";
      else if (c == '<') t += "&lt;";
      else if (c == '>') t += "&gt;";
      else if ((u8)c >= 0x20) t += c;
    }
    return t;
  };
  std::string s = std::format("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"{0:.0f}\" height=\"{1:.0f}\" viewBox=\"-20 -20 {0:.0f} {1:.0f}\" font-family=\"Consolas, monospace\" font-size=\"13\">\n", r.g.width + 40, r.g.height + 40);
  s += "<rect x=\"-20\" y=\"-20\" width=\"100%\" height=\"100%\" fill=\"#14171f\"/>\n";
  static const char* const color[] = {"#6b8afd", "#46c28e", "#e5606e", "#d7a65f"};
  for (auto& e : r.g.edges) {
    s += "<path fill=\"none\" stroke-width=\"1.4\" stroke=\"" + std::string(color[e.kind & 3]) + "\" d=\"";
    for (size_t i = 0; i < e.pts.size(); i++) s += std::format("{}{:.1f} {:.1f}", i ? " L" : "M", e.pts[i][0], e.pts[i][1]);
    s += "\"/>\n";
    if (!e.pts.empty()) s += std::format("<path fill=\"{}\" d=\"M{:.1f} {:.1f} l-4 -7 h8 z\"/>\n", color[e.kind & 3], e.pts.back()[0], e.pts.back()[1]);
  }
  for (size_t i = 0; i < r.g.nodes.size(); i++) {
    const GNode& n = r.g.nodes[i];
    s += std::format("<rect x=\"{:.1f}\" y=\"{:.1f}\" width=\"{:.1f}\" height=\"{:.1f}\" rx=\"5\" fill=\"#1d212c\" stroke=\"{}\"/>\n", n.x, n.y, n.w, n.h, i ? fi.loopDepth[i] ? "#8c6fd1" : "#3a4258" : "#e0b050");
    for (size_t k = 0; k < r.text[i].size(); k++)
      s += std::format("<text x=\"{:.1f}\" y=\"{:.1f}\" fill=\"#d6dbe8\" xml:space=\"preserve\">{}</text>\n", n.x + 8, n.y + 17 + 15 * (float)k, esc(r.text[i][k]));
  }
  return s + "</svg>\n";
}

}  // namespace nester
