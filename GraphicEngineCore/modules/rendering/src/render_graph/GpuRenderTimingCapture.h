#pragma once

#include "rendering/include/RenderOutput.h"

#include <cstddef>
#ifndef NOMINMAX
#  define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>

namespace nvrhi {
class ICommandList;
}

namespace Engine::Renderer {

struct GpuRenderTimestamp {
  std::string Name;
  uint64_t Ticks = 0;
};

inline auto MakeGpuRenderTiming(uint64_t frequency, bool disjoint, std::span<const GpuRenderTimestamp> stages,
                                uint64_t endTicks) -> std::optional<GpuRenderTiming> {
  if (disjoint || frequency == 0 || stages.empty()) {
    return std::nullopt;
  }
  const double millisecondsPerTick = 1000.0 / static_cast<double>(frequency);
  GpuRenderTiming timing;
  timing.Stages.reserve(stages.size());
  for (size_t index = 0; index < stages.size(); ++index) {
    const GpuRenderTimestamp& stage = stages[index];
    const uint64_t nextTicks = index + 1 == stages.size() ? endTicks : stages[index + 1].Ticks;
    if (nextTicks < stage.Ticks) {
      return std::nullopt;
    }
    timing.Stages.push_back(
        {.Name = stage.Name, .Milliseconds = static_cast<double>(nextTicks - stage.Ticks) * millisecondsPerTick});
  }
  timing.TotalMilliseconds = static_cast<double>(endTicks - stages.front().Ticks) * millisecondsPerTick;
  return timing;
}

// One disjoint query and one timestamp per boundary on the NVRHI D3D11 immediate context.
class GpuRenderTimingCapture {
public:
  void Begin(nvrhi::ICommandList* commandList, std::vector<std::string> stageNames);
  void MarkStage(size_t index);
  void End();
  auto Resolve() const -> std::optional<GpuRenderTiming>;

private:
  struct Stage {
    std::string Name;
    Microsoft::WRL::ComPtr<ID3D11Query> Start;
  };
  Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_Context;
  Microsoft::WRL::ComPtr<ID3D11Query> m_Disjoint;
  Microsoft::WRL::ComPtr<ID3D11Query> m_End;
  std::vector<Stage> m_Stages;
  bool m_Recording = false;
  bool m_Recorded = false;
};

} // namespace Engine::Renderer
