#include "rendering/src/render_graph/GpuRenderTimingCapture.h"

#include <nvrhi/nvrhi.h>
#include <utility>

namespace Engine::Renderer {

void GpuRenderTimingCapture::Begin(nvrhi::ICommandList* commandList, std::vector<std::string> stageNames) {
  ID3D11DeviceContext* context = commandList->getNativeObject(nvrhi::ObjectTypes::D3D11_DeviceContext);
  if (context == nullptr || stageNames.empty()) {
    return;
  }

  Microsoft::WRL::ComPtr<ID3D11Device> device;
  context->GetDevice(device.GetAddressOf());
  const D3D11_QUERY_DESC timestamp{D3D11_QUERY_TIMESTAMP, 0};
  const D3D11_QUERY_DESC disjoint{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
  if (FAILED(device->CreateQuery(&disjoint, m_Disjoint.GetAddressOf())) ||
      FAILED(device->CreateQuery(&timestamp, m_End.GetAddressOf()))) {
    return;
  }
  m_Stages.reserve(stageNames.size());
  for (auto& name : stageNames) {
    m_Stages.push_back({.Name = std::move(name), .Start = {}});
    Stage& stage = m_Stages.back();
    if (!stage.Name.empty() && FAILED(device->CreateQuery(&timestamp, stage.Start.GetAddressOf()))) {
      return;
    }
  }

  m_Context = context;
  m_Context->Begin(m_Disjoint.Get());
  m_Recording = true;
}

void GpuRenderTimingCapture::MarkStage(size_t index) {
  if (m_Recording && m_Stages.at(index).Start != nullptr) {
    m_Context->End(m_Stages.at(index).Start.Get());
  }
}

void GpuRenderTimingCapture::End() {
  if (!m_Recording) {
    return;
  }
  m_Context->End(m_End.Get());
  m_Context->End(m_Disjoint.Get());
  m_Recording = false;
  m_Recorded = true;
}

auto GpuRenderTimingCapture::Resolve() const -> std::optional<GpuRenderTiming> {
  if (!m_Recorded) {
    return std::nullopt;
  }
  constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
  D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint{};
  uint64_t endTicks = 0;
  if (m_Context->GetData(m_Disjoint.Get(), &disjoint, sizeof(disjoint), flags) != S_OK || disjoint.Disjoint ||
      disjoint.Frequency == 0 || m_Context->GetData(m_End.Get(), &endTicks, sizeof(endTicks), flags) != S_OK) {
    return std::nullopt;
  }

  std::vector<GpuRenderTimestamp> timestamps;
  timestamps.reserve(m_Stages.size());
  for (const Stage& stage : m_Stages) {
    if (stage.Start == nullptr) {
      continue;
    }
    uint64_t ticks = 0;
    if (m_Context->GetData(stage.Start.Get(), &ticks, sizeof(ticks), flags) != S_OK) {
      return std::nullopt;
    }
    timestamps.push_back({.Name = stage.Name, .Ticks = ticks});
  }
  return MakeGpuRenderTiming(disjoint.Frequency, disjoint.Disjoint != FALSE, timestamps, endTicks);
}

} // namespace Engine::Renderer
