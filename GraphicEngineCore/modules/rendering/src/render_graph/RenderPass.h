#pragma once

#include "rendering/include/renderer/Light.h"
#include "rendering/src/RenderPacket.h"
#include "rendering/src/render_graph/RGBuilder.h"
#include "rendering/src/render_graph/RenderContext.h"
#include "runtime/include/CoreExport.h"
#include "scene/include/components/CameraPostProcessing.h"
#include <memory>
#include <string>
#include <vector>

#ifdef _MSC_VER
#  pragma warning(push)
#  pragma warning(disable : 4251) // These engine DLL types intentionally expose same-toolchain member types.
#endif

namespace Engine {
class SceneRenderer;
}

namespace Engine::Renderer {

class FrameBlackboard;
class RenderContext;
class RenderView;

class ENGINE_API IRenderPass {
public:
  virtual ~IRenderPass() = default;

  virtual std::string GetName() const = 0;
  // A pass that records no GPU work may return an empty label.
  virtual std::string GetTimingLabel() const { return GetName(); }
  virtual bool HasSideEffect() const { return false; }
  virtual void Setup(RGBuilder& builder, FrameBlackboard& blackboard) = 0;
  virtual bool Execute(nvrhi::ICommandList* cmd, const RenderContext& ctx) = 0;
  virtual RGResourceID GetOutputID() const { return RGResourceID(); }
};

class ENGINE_API ShadowPass : public IRenderPass {
public:
  ShadowPass();

  std::string GetName() const override { return "ShadowPass"; }
  std::string GetTimingLabel() const override { return "Shadows"; }

  void Setup(::Engine::Renderer::RGBuilder& builder, ::Engine::Renderer::FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const ::Engine::Renderer::RenderContext& ctx) override;
  RGResourceID GetOutputID() const override { return m_ShadowMapID; }

private:
  RGResourceID m_ShadowMapID;
  nvrhi::TextureHandle m_ShadowMapTexture;
  std::vector<nvrhi::FramebufferHandle> m_ShadowFramebuffers;
};

class ENGINE_API ForwardPass : public ::Engine::Renderer::IRenderPass {
private:
  ::Engine::Renderer::RGResourceID m_ShadowMapInputID;
  Engine::SceneRenderer* m_SceneRenderer = nullptr;

public:
  explicit ForwardPass(Engine::SceneRenderer* sceneRenderer);

  std::string GetName() const override { return "ForwardPass"; }
  std::string GetTimingLabel() const override { return "Forward shading"; }
  bool HasSideEffect() const override { return true; }

  void Setup(::Engine::Renderer::RGBuilder& builder, ::Engine::Renderer::FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const ::Engine::Renderer::RenderContext& ctx) override;
};

class ENGINE_API DebugPass : public ::Engine::Renderer::IRenderPass {
public:
  explicit DebugPass(Engine::SceneRenderer* sceneRenderer);

  std::string GetName() const override { return "DebugPass"; }
  bool HasSideEffect() const override { return true; }

  void Setup(::Engine::Renderer::RGBuilder& builder, ::Engine::Renderer::FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const ::Engine::Renderer::RenderContext& ctx) override;

private:
  Engine::SceneRenderer* m_SceneRenderer = nullptr;
};

struct AmbientOcclusionResources {
  nvrhi::DeviceHandle Device;
  nvrhi::ShaderHandle VertexShader;
  nvrhi::ShaderHandle PixelShader;
  nvrhi::BindingLayoutHandle BindingLayout;
  nvrhi::BufferHandle ConstantsBuffer;
  nvrhi::GraphicsPipelineHandle Pipeline;
};

class ENGINE_API CameraAmbientOcclusionGeometryPass : public ::Engine::Renderer::IRenderPass {
public:
  CameraAmbientOcclusionGeometryPass(std::shared_ptr<AmbientOcclusionResources> resources,
                                     Engine::SceneRenderer* sceneRenderer);

  std::string GetName() const override { return "CameraAmbientOcclusionGeometryPass"; }
  std::string GetTimingLabel() const override { return "Ambient occlusion geometry"; }
  bool HasSideEffect() const override { return true; }
  void Setup(RGBuilder& builder, FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const RenderContext& ctx) override;

private:
  struct ViewResources {
    RenderView* View = nullptr;
    RGResourceID Depth;
    RGResourceID Normal;
    RGResourceID DepthStencil;
  };
  std::shared_ptr<AmbientOcclusionResources> m_Resources;
  Engine::SceneRenderer* m_SceneRenderer = nullptr;
  std::vector<ViewResources> m_Views;
};

class ENGINE_API CameraAmbientOcclusionPass : public ::Engine::Renderer::IRenderPass {
public:
  explicit CameraAmbientOcclusionPass(std::shared_ptr<AmbientOcclusionResources> resources);

  std::string GetName() const override { return "CameraAmbientOcclusionPass"; }
  std::string GetTimingLabel() const override { return "Ambient occlusion"; }
  bool HasSideEffect() const override { return true; }
  void Setup(RGBuilder& builder, FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const RenderContext& ctx) override;

private:
  struct ViewResources {
    RenderView* View = nullptr;
    RGResourceID Depth;
    RGResourceID Normal;
    RGResourceID Output;
  };
  std::shared_ptr<AmbientOcclusionResources> m_Resources;
  std::vector<ViewResources> m_Views;
};

struct CameraPostProcessResources {
  nvrhi::DeviceHandle Device;
  nvrhi::ShaderHandle VertexShader;
  nvrhi::ShaderHandle PixelShader;
  nvrhi::BindingLayoutHandle BindingLayout;
  nvrhi::SamplerHandle InputSampler;
  nvrhi::BufferHandle ConstantsBuffer;
  nvrhi::GraphicsPipelineHandle Pipeline;
};

class ENGINE_API CameraPostProcessPass : public ::Engine::Renderer::IRenderPass {
public:
  enum class Stage { Effect, BloomDownsample, BloomUpsample, BloomComposite };
  CameraPostProcessPass(std::shared_ptr<CameraPostProcessResources> resources, size_t effectIndex,
                        Stage stage = Stage::Effect, uint32_t pyramidLevel = 0);

  std::string GetName() const override { return "CameraPostProcessPass"; }
  std::string GetTimingLabel() const override;
  bool HasSideEffect() const override { return true; }
  void Setup(RGBuilder& builder, FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const RenderContext& ctx) override;

private:
  struct ViewResources {
    RenderView* View = nullptr;
    RGResourceID Input;
    RGResourceID BloomInput;
    RGResourceID Output;
    Engine::Ecs::CameraPostProcessEffect Effect;
    bool ExtractBright = false;
    bool BloomEnabled = false;
  };

  std::shared_ptr<CameraPostProcessResources> m_Resources;
  size_t m_EffectIndex = 0;
  Stage m_Stage = Stage::Effect;
  uint32_t m_PyramidLevel = 0;
  std::vector<ViewResources> m_Views;
};

class ENGINE_API CameraPostProcessCompositePass : public ::Engine::Renderer::IRenderPass {
public:
  explicit CameraPostProcessCompositePass(std::shared_ptr<CameraPostProcessResources> resources);
  std::string GetName() const override { return "CameraPostProcessCompositePass"; }
  std::string GetTimingLabel() const override { return "Post-process composite"; }
  bool HasSideEffect() const override { return true; }
  void Setup(RGBuilder& builder, FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const RenderContext& ctx) override;

private:
  struct ViewResources {
    RenderView* View = nullptr;
    RGResourceID Input;
    RGResourceID Output;
  };
  std::shared_ptr<CameraPostProcessResources> m_Resources;
  std::vector<ViewResources> m_Views;
};

struct DisplayTransformResources {
  nvrhi::DeviceHandle Device;
  nvrhi::ShaderHandle VertexShader;
  nvrhi::ShaderHandle PixelShader;
  nvrhi::BindingLayoutHandle BindingLayout;
  nvrhi::GraphicsPipelineHandle Pipeline;
};

class ENGINE_API DisplayTransformPass : public ::Engine::Renderer::IRenderPass {
public:
  explicit DisplayTransformPass(std::shared_ptr<DisplayTransformResources> resources);

  std::string GetName() const override { return "DisplayTransformPass"; }
  bool HasSideEffect() const override { return true; }

  void Setup(::Engine::Renderer::RGBuilder& builder, ::Engine::Renderer::FrameBlackboard& blackboard) override;
  bool Execute(nvrhi::ICommandList* cmd, const ::Engine::Renderer::RenderContext& ctx) override;

private:
  struct ViewResources {
    RenderView* View = nullptr;
    RGResourceID SceneColor;
    RGResourceID DisplayColor;
  };

  std::shared_ptr<DisplayTransformResources> m_Resources;
  std::vector<ViewResources> m_Views;
};
} // namespace Engine::Renderer

#ifdef _MSC_VER
#  pragma warning(pop)
#endif
