// Neşter - katmanlı grafik yerleşimi: akış grafiği ve çağrı grafiği için düğüm ve çizgi konumları
#pragma once
#include "nester/program.h"

namespace nester {

struct GNode {
  float w = 0, h = 0;  // girdi
  float x = 0, y = 0;  // sonuç: sol üst köşe
  int layer = 0;
};

struct GEdge {
  int from = 0, to = 0;
  int kind = 0;       // çizim için serbest alan
  bool back = false;  // geriye dönen kenar (döngü)
  std::vector<std::array<float, 2>> pts;  // köşeli çizginin noktaları; sonuncusu ok ucu
};

struct Graph {
  std::vector<GNode> nodes;  // 0: giriş
  std::vector<GEdge> edges;
  float width = 0, height = 0;
};

struct LayoutOptions {
  float gapX = 26, gapY = 18, track = 9;
  bool horizontal = false;  // soldan sağa (çağrı grafiği)
  int sweeps = 10;
};

// Düğümleri katmanlara dizer, çizgileri kutuların arasından köşeli olarak geçirir.
NESTER_API void layoutGraph(Graph& g, const LayoutOptions& o = {});

// Fonksiyonun döngü ve egemenlik bilgisi
struct FlowInfo {
  std::vector<int> idom;       // blok -> doğrudan egemeni (-1: giriş ya da ulaşılamıyor)
  std::vector<int> loopDepth;  // iç içe kaç döngünün içinde
  std::vector<int> loopHead;   // en içteki döngünün başı (-1: döngüde değil)
  int loops = 0;
};
NESTER_API FlowInfo flowInfo(const Function& f);

// Akış grafiği: her blok kod satırlarıyla. kind: 0 koşulsuz, 1 koşul doğru, 2 koşul yanlış, 3 switch
struct FlowGraph {
  Graph g;
  std::vector<std::vector<std::string>> text;  // blok -> satırlar
};
NESTER_API FlowGraph flowGraph(const Program& p, const Function& f, float charW = 7.0f, float lineH = 15.0f, size_t maxLines = 0);

// Tek başına açılabilen SVG
NESTER_API std::string flowSvg(const Program& p, const Function& f);

}  // namespace nester
