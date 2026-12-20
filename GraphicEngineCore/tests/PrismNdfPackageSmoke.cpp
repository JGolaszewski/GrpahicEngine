#include "runtime/include/PrismNdfInferenceService.h"
#include "scene/include/SceneDocument.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <ranges>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

namespace {

auto IsFinitePayload(const Engine::PrismNdfData& payload) -> bool {
  return payload.baseNonnegative && std::isfinite(payload.normalization) && payload.normalization > 0.0F &&
         payload.residuals.size() == Engine::PrismNdfSampleCount &&
         std::ranges::all_of(payload.zernikeCoefficients, [](float value) { return std::isfinite(value); }) &&
         std::ranges::all_of(payload.residuals, [](float value) { return std::isfinite(value); });
}

auto HasCompleteTiming(const Engine::PrismNdfInferenceTiming& timing) -> bool {
  using Phase = Engine::PrismNdfInferencePhase;
  constexpr std::array expected{Phase::Tokenizing, Phase::Encoding, Phase::Retrieving,
                                Phase::Decoding,   Phase::Reconstructing, Phase::Normalizing};
  if (timing.stages.size() != expected.size()) {
    return false;
  }
  double sum = 0.0;
  for (size_t index = 0; index < expected.size(); ++index) {
    const auto& stage = timing.stages.at(index);
    if (stage.phase != expected.at(index) || !std::isfinite(stage.milliseconds) || stage.milliseconds < 0.0) {
      return false;
    }
    sum += stage.milliseconds;
  }
  return sum > 0.0 && std::abs(timing.totalMilliseconds - sum) < 1e-8;
}

auto CheckFailedRequestTiming(Engine::PrismNdfInferenceService& service, uint64_t previousRequest) -> bool {
  const auto request = service.Start("anisotropy=120%", false);
  if (!request || service.Poll(previousRequest)) {
    return false;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (std::chrono::steady_clock::now() < deadline) {
    const auto status = service.Poll(*request);
    if (!status || status->result) {
      return false;
    }
    if (status->phase == Engine::PrismNdfInferencePhase::Failed) {
      const auto& timing = status->timing;
      return timing.stages.size() == 1 && timing.stages.front().phase == Engine::PrismNdfInferencePhase::Tokenizing &&
             timing.totalMilliseconds == timing.stages.front().milliseconds;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  return false;
}

} // namespace

auto Run(int argc, char** argv) -> int {
  if (argc != 2) {
    std::cerr << "Usage: PrismNdfPackageSmoke <package-bin-directory>\n";
    return 2;
  }

  const std::filesystem::path packageBin = std::filesystem::absolute(argv[1]);
  Engine::PrismNdfInferenceService service({
      .modelDirectory = packageBin / "models" / "prism",
      .pythonExecutable = packageBin / "python" / "python.exe",
      .tokenizerWorker = packageBin / "python" / "prism_tokenizer_worker.py",
  });
  constexpr std::string_view prompt = "polished titanium with fine brushed anisotropic highlights";
  auto request = service.Start(prompt, true);
  if (!request) {
    std::cerr << "Could not start packaged PRISM generation: " << request.error().Message << '\n';
    return 1;
  }

  constexpr auto timeout = std::chrono::minutes(15);
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    const auto status = service.Poll(*request);
    if (!status) {
      std::cerr << "PRISM generation request disappeared before reaching a terminal state\n";
      return 1;
    }
    if (status->phase == Engine::PrismNdfInferencePhase::Failed ||
        status->phase == Engine::PrismNdfInferencePhase::Cancelled) {
      std::cerr << "Packaged PRISM generation failed: " << status->message << '\n';
      return 1;
    }
    if (status->phase == Engine::PrismNdfInferencePhase::Completed) {
      if (!status->result || status->prompt != prompt || !status->directional || status->modelProvenance.empty() ||
          !IsFinitePayload(*status->result)) {
        std::cerr << "Packaged PRISM generation returned incomplete or invalid material data\n";
        return 1;
      }
      if (!HasCompleteTiming(status->timing) || !CheckFailedRequestTiming(service, *request)) {
        std::cerr << "Packaged PRISM generation returned incorrect or stale stage timings\n";
        return 1;
      }
      Engine::SceneDocument document;
      Engine::SceneEntityDocument entity;
      entity.id = 1;
      entity.primitiveType = "sphere";
      entity.material.emplace();
      entity.material->brdfModel = "prismNdf";
      entity.material->generatedNdf.emplace();
      entity.material->generatedNdf->data = *status->result;
      entity.material->generatedNdf->directional = status->directional;
      entity.material->generatedNdf->prompt = status->prompt;
      entity.material->generatedNdf->modelVersion = status->modelProvenance;
      document.entities.push_back(std::move(entity));
      const auto savePath = std::filesystem::temp_directory_path() /
                            ("GraphicEnginePrismPackageSmoke-" +
                             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".scene");
      std::string saveError;
      if (!Engine::SceneSerializer::SaveAtomic(savePath, document, saveError)) {
        std::cerr << "Generated PRISM payload could not be saved: " << saveError << '\n';
        return 1;
      }
      const auto reloaded = Engine::SceneSerializer::Load(savePath);
      std::error_code cleanupError;
      std::filesystem::remove(savePath, cleanupError);
      if (!reloaded || reloaded.document.entities.size() != 1U ||
          !reloaded.document.entities.front().material.has_value() ||
          !reloaded.document.entities.front().material->generatedNdf.has_value()) {
        std::cerr << "Generated PRISM material could not be reloaded: " << reloaded.error << '\n';
        return 1;
      }
      const auto& loadedNdf = *reloaded.document.entities.front().material->generatedNdf;
      if (loadedNdf.data.zernikeCoefficients != status->result->zernikeCoefficients ||
          loadedNdf.data.residuals != status->result->residuals ||
          loadedNdf.data.normalization != status->result->normalization || loadedNdf.prompt != prompt ||
          loadedNdf.directional != status->directional || loadedNdf.modelVersion != status->modelProvenance) {
        std::cerr << "Generated PRISM payload changed during material save/reload\n";
        return 1;
      }
      std::cout << "Packaged PRISM v1.1 inference generated direct 45-term coefficients and 16384 residual samples; "
                   "normalization="
                << status->result->normalization << ", provenance=" << status->modelProvenance
                << "; material save/reload retained coefficients, residuals, prompt, and model provenance\n";
      std::cout << "PRISM timings verified across six stages (" << status->timing.totalMilliseconds
                << " ms total) and a subsequent failed request\n";
      return 0;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  std::cerr << "Packaged PRISM generation exceeded the 15-minute timeout\n";
  return 1;
}

auto main(int argc, char** argv) -> int {
  try {
    return Run(argc, argv);
  } catch (const std::exception& exception) {
    std::fprintf(stderr, "Packaged PRISM smoke test threw an exception: %s\n", exception.what());
    return 1;
  } catch (...) {
    std::fputs("Packaged PRISM smoke test threw an unknown exception\n", stderr);
    return 1;
  }
}
