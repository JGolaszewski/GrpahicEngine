#include "assets/include/AssetManager.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

class TemporaryProject final {
public:
  TemporaryProject() {
    const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
    m_Root = std::filesystem::temp_directory_path() / ("GraphicEngineScenePersistenceTests-" + std::to_string(nonce));
    std::filesystem::create_directories(m_Root);
  }

  TemporaryProject(const TemporaryProject&) = delete;
  auto operator=(const TemporaryProject&) -> TemporaryProject& = delete;
  TemporaryProject(TemporaryProject&&) = delete;
  auto operator=(TemporaryProject&&) -> TemporaryProject& = delete;

  ~TemporaryProject() noexcept {
    std::error_code ignored;
    try {
      std::filesystem::remove_all(m_Root, ignored);
    } catch (...) {
      std::fputs("Scene persistence test workspace cleanup failed\n", stderr);
    }
  }

  [[nodiscard]] auto Root() const noexcept -> const std::filesystem::path& { return m_Root; }

private:
  std::filesystem::path m_Root;
};

TEST(ScenePersistenceTests, RoundTripsFieldsAndRejectsTraversalWithoutOverwritingValidFile) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  document.unitsPerMeter = 0.25F;
  document.ambientLight = {.Enabled = false, .Color = {0.8F, 0.6F, 0.4F}, .Intensity = 0.35F};
  Engine::SceneEntityDocument entity;
  entity.id = 23;
  entity.name = "persisted entity";
  entity.primitiveType = "cube";
  entity.position = {1.0F, -2.0F, 3.5F};
  entity.forceWireframe = true;
  Engine::SceneMaterialDocument material;
  material.brdfModel = "gtr";
  material.gtrGamma = 3.5F;
  material.baseColorTexCoord = 2;
  material.normalTexCoord = 3;
  material.normalScale = 2.25F;
  material.baseColorTextureTransform.offset = {0.25F, -0.5F};
  material.baseColorTextureTransform.scale = {2.0F, 0.5F};
  material.baseColorTextureTransform.rotation = 0.75F;
  material.normalTextureTransform.offset = {-0.25F, 0.5F};
  material.normalTextureTransform.scale = {0.5F, 2.0F};
  material.normalTextureTransform.rotation = -0.5F;
  material.textureAnisotropyLevels = {0, 1, 2, 8, 16};
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("level.scene.json", document, error)) << error;
  const auto originalBytes = [&project] {
    std::ifstream input(project.Root() / "level.scene.json", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();

  EXPECT_FALSE(assets.SaveScene("../escaped.scene.json", document, error));
  EXPECT_EQ(originalBytes, [&project] {
    std::ifstream input(project.Root() / "level.scene.json", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }());

  const auto loaded = assets.LoadScene("level.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  EXPECT_FLOAT_EQ(loaded.document.unitsPerMeter, 0.25F);
  EXPECT_FALSE(loaded.document.ambientLight.Enabled);
  EXPECT_EQ(loaded.document.ambientLight.Color, (std::array<float, 3>{0.8F, 0.6F, 0.4F}));
  EXPECT_FLOAT_EQ(loaded.document.ambientLight.Intensity, 0.35F);
  EXPECT_EQ(loaded.document.entities.front().id, 23U);
  EXPECT_EQ(loaded.document.entities.front().name, "persisted entity");
  ASSERT_TRUE(loaded.document.entities.front().primitiveType.has_value());
  EXPECT_EQ(*loaded.document.entities.front().primitiveType, "cube");
  EXPECT_EQ(loaded.document.entities.front().position, (std::array<float, 3>{1.0F, -2.0F, 3.5F}));
  EXPECT_TRUE(loaded.document.entities.front().forceWireframe);
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "gtr");
  EXPECT_FLOAT_EQ(loaded.document.entities.front().material->gtrGamma, 3.5F);
  EXPECT_EQ(loaded.document.entities.front().material->baseColorTexCoord, 2U);
  EXPECT_EQ(loaded.document.entities.front().material->normalTexCoord, 3U);
  EXPECT_FLOAT_EQ(loaded.document.entities.front().material->normalScale, 2.25F);
  EXPECT_EQ(loaded.document.entities.front().material->baseColorTextureTransform.offset,
            (std::array<float, 2>{0.25F, -0.5F}));
  EXPECT_EQ(loaded.document.entities.front().material->baseColorTextureTransform.scale,
            (std::array<float, 2>{2.0F, 0.5F}));
  EXPECT_FLOAT_EQ(loaded.document.entities.front().material->baseColorTextureTransform.rotation, 0.75F);
  EXPECT_EQ(loaded.document.entities.front().material->normalTextureTransform.offset,
            (std::array<float, 2>{-0.25F, 0.5F}));
  EXPECT_EQ(loaded.document.entities.front().material->normalTextureTransform.scale,
            (std::array<float, 2>{0.5F, 2.0F}));
  EXPECT_FLOAT_EQ(loaded.document.entities.front().material->normalTextureTransform.rotation, -0.5F);
  EXPECT_EQ(loaded.document.entities.front().material->textureAnisotropyLevels,
            (std::array<uint32_t, 5>{0, 1, 2, 8, 16}));
  EXPECT_TRUE(loaded.document.entities.front().hasMeshRenderer);
}

TEST(ScenePersistenceTests, MissingTextureAnisotropyValuesDefaultToGlobalCapAndInvalidValuesAreRejected) {
  TemporaryProject project;
  const auto path = project.Root() / "anisotropy.scene.json";
  {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene
        << R"({"schemaVersion":3,"unitsPerMeter":1.0,"entities":[{"id":1,"name":"M","primitiveType":"cube","material":{}}]})";
    ASSERT_TRUE(scene.good());
  }
  auto loaded = Engine::SceneSerializer::Load(path);
  ASSERT_TRUE(loaded) << loaded.error;
  const auto& restoredMaterial = loaded.document.entities.front().material;
  ASSERT_TRUE(restoredMaterial.has_value());
  EXPECT_EQ(restoredMaterial->textureAnisotropyLevels, (std::array<uint32_t, 5>{}));

  {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene
        << R"({"schemaVersion":3,"unitsPerMeter":1.0,"entities":[{"id":1,"name":"M","primitiveType":"cube","material":{"textureAnisotropyLevels":[0,1,3,8,16]}}]})";
    ASSERT_TRUE(scene.good());
  }
  loaded = Engine::SceneSerializer::Load(path);
  EXPECT_FALSE(loaded);
  EXPECT_NE(loaded.error.find("textureAnisotropyLevels"), std::string::npos);
}

TEST(ScenePersistenceTests, GeneratedNdfCoefficientsResidualAndPromptRoundTrip) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 1;
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "prismNdf";
  material.generatedNdf.emplace();
  material.generatedNdf->directional = true;
  material.generatedNdf->data.centerOffset = {0.12F, -0.07F};
  material.generatedNdf->data.filterDecodedNdf = true;
  material.generatedNdf->data.forceIsotropic = true;
  material.generatedNdf->data.ringFilterStrength = 0.5F;
  material.generatedNdf->data.singleLobeStrength = 0.75F;
  material.generatedNdf->data.preserveSingleLobeProfile = true;
  material.generatedNdf->data.filterPixelFootprint = true;
  material.generatedNdf->data.iblSampleCount = 512;
  material.generatedNdf->prompt = "brushed cobalt metal, fine anisotropic grain";
  material.generatedNdf->modelVersion = "prism-models-v1";
  material.generatedNdf->exporterVersion = "decoder-v2";
  material.generatedNdf->data.normalization = 0.875F;
  material.generatedNdf->data.baseNonnegative = true;
  material.generatedNdf->data.residualsEnabled = false;
  material.generatedNdf->data.residualFilter = Engine::PrismNdfResidualFilter::QuinticUv;
  material.generatedNdf->data.horizonFade = false;
  material.generatedNdf->data.mipmappedResiduals = false;
  material.generatedNdf->data.equalAngleResiduals = false;
  material.generatedNdf->data.residuals.resize(Engine::PrismNdfSampleCount);
  for (size_t index = 0; index < Engine::PrismNdfCoefficientCount; ++index) {
    material.generatedNdf->data.zernikeCoefficients[index] = static_cast<float>(index) * 0.125F;
  }
  for (size_t index = 0; index < Engine::PrismNdfSampleCount; ++index) {
    material.generatedNdf->data.residuals[index] = static_cast<float>(static_cast<int>(index % 17) - 8) * 0.001F;
  }
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("generated-ndf.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("generated-ndf.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  const auto& restoredMaterial = loaded.document.entities.front().material;
  ASSERT_TRUE(restoredMaterial.has_value());
  const auto& generatedNdf = restoredMaterial->generatedNdf;
  ASSERT_TRUE(generatedNdf.has_value());
  const auto& restored = *generatedNdf;
  EXPECT_EQ(restored.dataVersion, Engine::PrismNdfDataVersion);
  EXPECT_EQ(restored.data.zernikeCoefficients, material.generatedNdf->data.zernikeCoefficients);
  EXPECT_EQ(restored.data.residuals, material.generatedNdf->data.residuals);
  EXPECT_FLOAT_EQ(restored.data.normalization, 0.875F);
  EXPECT_TRUE(restored.data.baseNonnegative);
  EXPECT_FALSE(restored.data.residualsEnabled);
  EXPECT_EQ(restored.data.residualFilter, Engine::PrismNdfResidualFilter::QuinticUv);
  EXPECT_FALSE(restored.data.horizonFade);
  EXPECT_FALSE(restored.data.mipmappedResiduals);
  EXPECT_FALSE(restored.data.equalAngleResiduals);
  EXPECT_EQ(restored.data.centerOffset, material.generatedNdf->data.centerOffset);
  EXPECT_EQ(restored.data.filterDecodedNdf, material.generatedNdf->data.filterDecodedNdf);
  EXPECT_EQ(restored.data.forceIsotropic, material.generatedNdf->data.forceIsotropic);
  EXPECT_FLOAT_EQ(restored.data.ringFilterStrength, 0.5F);
  EXPECT_FLOAT_EQ(restored.data.singleLobeStrength, 0.75F);
  EXPECT_TRUE(restored.data.preserveSingleLobeProfile);
  EXPECT_TRUE(restored.data.filterPixelFootprint);
  EXPECT_EQ(restored.data.iblSampleCount, 512U);
  EXPECT_EQ(restored.prompt, material.generatedNdf->prompt);
  EXPECT_EQ(restored.modelVersion, "prism-models-v1");
  EXPECT_EQ(restored.exporterVersion, "decoder-v2");
  EXPECT_TRUE(restored.directional);

  std::ifstream savedScene(project.Root() / "generated-ndf.scene.json");
  const auto materialJson = nlohmann::json::parse(savedScene);
  EXPECT_EQ(materialJson.at("schemaVersion"), Engine::CurrentSceneSchemaVersion);
  EXPECT_EQ(materialJson.at("entities").at(0).at("material").at("generatedNdf").at("residuals").size(),
            Engine::PrismNdfSampleCount);
  EXPECT_EQ(materialJson.at("entities").at(0).at("material").at("generatedNdf").at("residualFilter"), "quinticUv");
  EXPECT_TRUE(materialJson.at("entities").at(0).at("material").at("generatedNdf").at("baseNonnegative").get<bool>());
}

TEST(ScenePersistenceTests, GeneratedNdfResidualsStayOffCommonMaterialStackLayouts) {
  EXPECT_TRUE(Engine::PrismNdfData{}.residuals.empty());
  EXPECT_LT(sizeof(Engine::SceneGeneratedNdfDocument), std::size_t{1024});
  EXPECT_LT(sizeof(Engine::SceneMaterialDocument), std::size_t{2048});
}

TEST(ScenePersistenceTests, GeneratedNdfLoadsLegacy64GridAndResamplesWhenCanonicalGridIsLarger) {
  TemporaryProject project;
  const auto path = project.Root() / "legacy-generated-ndf.scene.json";
  std::vector<float> legacyResiduals(size_t{64} * 64);
  for (uint32_t y = 0; y < 64; ++y) {
    for (uint32_t x = 0; x < 64; ++x) {
      legacyResiduals[static_cast<size_t>(y) * 64U + x] = static_cast<float>(x + y * 64U);
    }
  }
  const nlohmann::json generated = {{"gridSize", 64},
                                    {"degree", Engine::PrismNdfDegree},
                                    {"dataVersion", 1},
                                    {"normalization", 1.0F},
                                    {"zernikeCoefficients", std::vector<float>(Engine::PrismNdfCoefficientCount, 0.0F)},
                                    {"residuals", legacyResiduals}};
  {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene << nlohmann::json{{"schemaVersion", Engine::CurrentSceneSchemaVersion},
                            {"unitsPerMeter", 1.0F},
                            {"entities",
                             {{{"id", 1},
                               {"primitiveType", "sphere"},
                               {"material", {{"brdfModel", "prismNdf"}, {"generatedNdf", generated}}}}}}};
  }

  const auto loaded = Engine::SceneSerializer::Load(path);
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  const auto& material = loaded.document.entities.front().material.value();
  ASSERT_TRUE(material.generatedNdf.has_value());
  const auto& migrated = material.generatedNdf.value();
  EXPECT_TRUE(migrated.data.residualsEnabled);
  EXPECT_EQ(migrated.data.residualFilter, Engine::PrismNdfResidualFilter::Bilinear);
  EXPECT_TRUE(migrated.data.horizonFade);
  EXPECT_TRUE(migrated.data.mipmappedResiduals);
  EXPECT_TRUE(migrated.data.equalAngleResiduals);
  EXPECT_FALSE(migrated.data.baseNonnegative);
  EXPECT_EQ(migrated.gridSize, Engine::PrismNdfGridSize);
  EXPECT_EQ(migrated.data.residuals.front(), legacyResiduals.front());
  EXPECT_EQ(migrated.data.residuals.back(), legacyResiduals.back());
  if constexpr (Engine::PrismNdfGridSize == 128) {
    EXPECT_NEAR(migrated.data.residuals[1], 63.0F / 127.0F, 1.0e-6F);
    EXPECT_NEAR(migrated.data.residuals[Engine::PrismNdfGridSize], 63.0F * 64.0F / 127.0F, 1.0e-5F);
  } else {
    EXPECT_EQ(migrated.data.residuals, legacyResiduals);
  }
}

TEST(ScenePersistenceTests, GeneratedNdfV5KeepsExistingFilterAndDefaultsSingleLobeOff) {
  TemporaryProject project;
  const auto path = project.Root() / "legacy-generated-ndf-v5.scene.json";
  const nlohmann::json generated = {
      {"gridSize", Engine::PrismNdfGridSize},
      {"degree", Engine::PrismNdfDegree},
      {"dataVersion", 5},
      {"normalization", 1.0F},
      {"ringFilterStrength", 0.5F},
      {"zernikeCoefficients", std::vector<float>(Engine::PrismNdfCoefficientCount, 0.0F)},
      {"residuals", std::vector<float>(Engine::PrismNdfSampleCount, 0.0F)},
  };
  {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene << nlohmann::json{{"schemaVersion", Engine::CurrentSceneSchemaVersion},
                            {"unitsPerMeter", 1.0F},
                            {"entities",
                             {{{"id", 1},
                               {"primitiveType", "sphere"},
                               {"material", {{"brdfModel", "prismNdf"}, {"generatedNdf", generated}}}}}}};
  }
  const auto loaded = Engine::SceneSerializer::Load(path);
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  const auto& material = loaded.document.entities.front().material;
  ASSERT_TRUE(material && material->generatedNdf);
  EXPECT_EQ(material->generatedNdf->dataVersion, Engine::PrismNdfDataVersion);
  EXPECT_FLOAT_EQ(material->generatedNdf->data.ringFilterStrength, 0.5F);
  EXPECT_FLOAT_EQ(material->generatedNdf->data.singleLobeStrength, 0.0F);
  EXPECT_FALSE(material->generatedNdf->data.preserveSingleLobeProfile);
}

TEST(ScenePersistenceTests, GeneratedNdfV2DefaultsToUnclampedBasisWhenMigrated) {
  TemporaryProject project;
  const auto path = project.Root() / "legacy-generated-ndf-v2.scene.json";
  const nlohmann::json generated = {
      {"gridSize", Engine::PrismNdfGridSize},
      {"degree", Engine::PrismNdfDegree},
      {"dataVersion", 2},
      {"normalization", 1.0F},
      {"zernikeCoefficients", std::vector<float>(Engine::PrismNdfCoefficientCount, 0.0F)},
      {"residuals", std::vector<float>(Engine::PrismNdfSampleCount, 0.0F)},
  };
  {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene << nlohmann::json{{"schemaVersion", Engine::CurrentSceneSchemaVersion},
                            {"unitsPerMeter", 1.0F},
                            {"entities", {{{"id", 1}, {"primitiveType", "sphere"},
                                           {"material", {{"brdfModel", "prismNdf"}, {"generatedNdf", generated}}}}}}};
  }
  const auto loaded = Engine::SceneSerializer::Load(path);
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_FALSE(loaded.document.entities.empty());
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  ASSERT_TRUE(loaded.document.entities.front().material->generatedNdf.has_value());
  const auto& restored = *loaded.document.entities.front().material->generatedNdf;
  EXPECT_EQ(restored.dataVersion, Engine::PrismNdfDataVersion);
  EXPECT_FALSE(restored.data.baseNonnegative);
}

TEST(ScenePersistenceTests, GeneratedNdfRejectsWrongCoefficientCountAndUnsupportedVersion) {
  TemporaryProject project;
  const auto path = project.Root() / "invalid-generated-ndf.scene.json";
  nlohmann::json generated = {{"gridSize", Engine::PrismNdfGridSize},
                              {"degree", Engine::PrismNdfDegree},
                              {"dataVersion", Engine::PrismNdfDataVersion},
                              {"normalization", 1.0F},
                              {"zernikeCoefficients", std::vector<float>(44, 0.0F)},
                              {"residuals", std::vector<float>(Engine::PrismNdfSampleCount, 0.0F)}};
  const auto writeScene = [&path, &generated]() {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene << nlohmann::json{{"schemaVersion", Engine::CurrentSceneSchemaVersion},
                            {"unitsPerMeter", 1.0F},
                            {"entities",
                             {{{"id", 1},
                               {"primitiveType", "sphere"},
                               {"material", {{"brdfModel", "prismNdf"}, {"generatedNdf", generated}}}}}}};
  };
  writeScene();
  EXPECT_FALSE(Engine::SceneSerializer::Load(path));

  generated["zernikeCoefficients"] = std::vector<float>(Engine::PrismNdfCoefficientCount, 0.0F);
  generated["dataVersion"] = Engine::PrismNdfDataVersion + 1;
  writeScene();
  EXPECT_FALSE(Engine::SceneSerializer::Load(path));
}

TEST(ScenePersistenceTests, SchemasOneThroughEightRemainLoadableWithoutGeneratedNdfRuntimeData) {
  TemporaryProject project;
  const auto path = project.Root() / "legacy-schema.scene.json";
  for (uint32_t version = 1; version <= 8; ++version) {
    {
      std::ofstream scene(path, std::ios::binary | std::ios::trunc);
      scene << nlohmann::json{
          {"schemaVersion", version},
          {"unitsPerMeter", 1.0F},
          {"entities", {{{"id", 1}, {"primitiveType", "cube"}, {"material", nlohmann::json::object()}}}}};
      ASSERT_TRUE(scene.good());
    }
    const auto loaded = Engine::SceneSerializer::Load(path);
    ASSERT_TRUE(loaded) << "schema=" << version << " " << loaded.error;
    EXPECT_EQ(loaded.document.schemaVersion, version);
    ASSERT_EQ(loaded.document.entities.size(), 1U);
    ASSERT_TRUE(loaded.document.entities.front().material.has_value());
    const auto& material = *loaded.document.entities.front().material;
    EXPECT_EQ(material.brdfModel, "ggx");
    EXPECT_EQ(material.workflow, "metallicRoughness");
    EXPECT_FALSE(material.generatedNdf.has_value());
    EXPECT_FLOAT_EQ(material.metallic, 0.0F);
    EXPECT_FLOAT_EQ(material.roughness, 0.5F);
  }
}

TEST(ScenePersistenceTests, GeneratedNdfValidationFailureMatrixRejectsInvalidPayloads) {
  TemporaryProject project;
  const auto path = project.Root() / "generated-ndf-invalid.scene.json";
  const auto validPayload = [] {
    return nlohmann::json{{"gridSize", Engine::PrismNdfGridSize},
                          {"degree", Engine::PrismNdfDegree},
                          {"dataVersion", Engine::PrismNdfDataVersion},
                          {"normalization", 1.0F},
                          {"zernikeCoefficients", std::vector<float>(Engine::PrismNdfCoefficientCount, 0.0F)},
                          {"residuals", std::vector<float>(Engine::PrismNdfSampleCount, 0.0F)}};
  };
  const auto write = [&path](const nlohmann::json& payload, std::string_view brdf = "prismNdf", bool include = true) {
    nlohmann::json material{{"brdfModel", brdf}};
    if (include) {
      material["generatedNdf"] = payload;
    }
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene << nlohmann::json{{"schemaVersion", Engine::CurrentSceneSchemaVersion},
                            {"unitsPerMeter", 1.0F},
                            {"entities", {{{"id", 1}, {"primitiveType", "sphere"}, {"material", material}}}}};
  };
  const auto expectRejected = [&path, &write](const nlohmann::json& payload, std::string_view brdf = "prismNdf",
                                              bool include = true) {
    write(payload, brdf, include);
    EXPECT_FALSE(Engine::SceneSerializer::Load(path)) << payload.dump();
  };

  auto payload = validPayload();
  expectRejected(payload, "prismNdf", false);
  expectRejected(payload, "ggx", true);
  payload = validPayload();
  payload["gridSize"] = Engine::PrismNdfGridSize + 1;
  expectRejected(payload);
  payload = validPayload();
  payload["degree"] = Engine::PrismNdfDegree - 1;
  expectRejected(payload);
  payload = validPayload();
  payload["zernikeCoefficients"] = std::vector<float>(Engine::PrismNdfCoefficientCount - 1, 0.0F);
  expectRejected(payload);
  payload = validPayload();
  payload["residuals"] = std::vector<float>(Engine::PrismNdfSampleCount - 1, 0.0F);
  expectRejected(payload);
  payload = validPayload();
  payload["zernikeCoefficients"][7] = std::numeric_limits<float>::infinity();
  expectRejected(payload);
  payload = validPayload();
  payload["residuals"][11] = std::numeric_limits<float>::quiet_NaN();
  expectRejected(payload);
  payload = validPayload();
  payload["normalization"] = 0.0F;
  expectRejected(payload);
  payload = validPayload();
  payload["normalization"] = std::numeric_limits<float>::infinity();
  expectRejected(payload);
  payload = validPayload();
  payload["residualsEnabled"] = "false";
  expectRejected(payload);
  payload = validPayload();
  payload["residualFilter"] = "unknown";
  expectRejected(payload);
  payload = validPayload();
  payload["residualFilter"] = 1;
  expectRejected(payload);
  const nlohmann::json invalidOptions{{"ringFilterStrength", 1.5},
                                      {"singleLobeStrength", -0.5},
      {"preserveSingleLobeProfile", 1},
                                      {"filterPixelFootprint", "enabled"},
                                      {"iblSampleCount", 100000}};
  for (const auto& [key, invalid] : invalidOptions.items()) {
    payload = validPayload();
    payload[key] = invalid;
    expectRejected(payload);
  }
  for (const char* option : {"horizonFade", "mipmappedResiduals", "equalAngleResiduals"}) {
    payload = validPayload();
    payload[option] = "enabled";
    expectRejected(payload);
  }
  payload = validPayload();
  payload["dataVersion"] = Engine::PrismNdfDataVersion + 1;
  expectRejected(payload);
}

TEST(ScenePersistenceTests, InvalidGeneratedNdfSavePreservesExistingSceneFile) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 1;
  entity.primitiveType = "sphere";
  entity.material.emplace();
  document.entities.push_back(entity);
  std::string error;
  ASSERT_TRUE(assets.SaveScene("preserve.scene.json", document, error)) << error;
  const auto path = project.Root() / "preserve.scene.json";
  const auto readBytes = [&path] {
    std::ifstream file(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  };
  const std::string original = readBytes();

  auto& optionalMaterial = document.entities.front().material;
  if (!optionalMaterial.has_value()) {
    FAIL() << "Expected the saved document fixture to contain a material";
    return;
  }
  auto& material = optionalMaterial.value();
  material.brdfModel = "prismNdf";
  material.generatedNdf.emplace();
  EXPECT_TRUE(material.generatedNdf->data.residuals.empty());
  EXPECT_FALSE(assets.SaveScene("preserve.scene.json", document, error));
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(readBytes(), original);
  material.generatedNdf->data.residuals.resize(Engine::PrismNdfSampleCount);
  material.generatedNdf->data.normalization = std::numeric_limits<float>::quiet_NaN();
  EXPECT_FALSE(assets.SaveScene("preserve.scene.json", document, error));
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(readBytes(), original);
  const auto stillValid = assets.LoadScene("preserve.scene.json");
  ASSERT_TRUE(stillValid) << stillValid.error;
  const auto& stillValidMaterial = stillValid.document.entities.front().material;
  ASSERT_TRUE(stillValidMaterial.has_value());
  EXPECT_EQ(stillValidMaterial->brdfModel, "ggx");
}

TEST(ScenePersistenceTests, LegacyAuthoredMeshSettingsRestoreMeshRendererPresence) {
  TemporaryProject project;
  const auto path = project.Root() / "legacy-mesh.scene.json";
  {
    std::ofstream scene(path, std::ios::binary | std::ios::trunc);
    scene
        << R"({"schemaVersion":3,"unitsPerMeter":1.0,"entities":[{"id":1,"name":"Mesh","render":{"visible":true,"forceWireframe":true,"disableDepthTest":false,"castShadows":true,"receiveShadows":true}}]})";
    ASSERT_TRUE(scene.good());
  }

  const auto loaded = Engine::SceneSerializer::Load(path);
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  EXPECT_TRUE(loaded.document.entities.front().hasMeshRenderer);
}

TEST(ScenePersistenceTests, BeckmannMaterialModelRoundTripsAndUnsupportedModelsAreRejected) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 7;
  entity.name = "Beckmann";
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "beckmann";
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("beckmann.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("beckmann.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "beckmann");

  material.brdfModel = "unknown";
  document.entities.front().material = material;
  EXPECT_FALSE(assets.SaveScene("unsupported.scene.json", document, error));
}

TEST(ScenePersistenceTests, GaussMaterialModelRoundTrips) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 8;
  entity.name = "Gauss";
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "gauss";
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("gauss.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("gauss.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "gauss");
}

TEST(ScenePersistenceTests, BlinnPhongMaterialModelRoundTrips) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 9;
  entity.name = "Blinn-Phong";
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "blinnPhong";
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("blinn-phong.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("blinn-phong.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "blinnPhong");
}

TEST(ScenePersistenceTests, AshikhminShirleyModelAndAnisotropicRoughnessRoundTrip) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 10;
  entity.name = "Ashikhmin-Shirley";
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "ashikhminShirley";
  material.anisotropicRoughnessU = 0.2F;
  material.anisotropicRoughnessV = 0.8F;
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("ashikhmin-shirley.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("ashikhmin-shirley.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "ashikhminShirley");
  EXPECT_FLOAT_EQ(loaded.document.entities.front().material->anisotropicRoughnessU, 0.2F);
  EXPECT_FLOAT_EQ(loaded.document.entities.front().material->anisotropicRoughnessV, 0.8F);
}

TEST(ScenePersistenceTests, SchlickMaterialModelRoundTrips) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 11;
  entity.name = "Schlick";
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "schlick";
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("schlick.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("schlick.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "schlick");
}

TEST(ScenePersistenceTests, SawickiMaterialModelRoundTrips) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument entity;
  entity.id = 12;
  entity.name = "Sawicki";
  entity.primitiveType = "sphere";
  Engine::SceneMaterialDocument material;
  material.brdfModel = "sawicki";
  entity.material = material;
  document.entities.push_back(entity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("sawicki.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("sawicki.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "sawicki");
}

TEST(ScenePersistenceTests, SchemaThreeRoundTripsSceneRootAndEmptyHierarchyEntities) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneEntityDocument root;
  root.id = 1;
  root.identityGuid = Engine::SceneGuidDocument{.high = 8, .low = 1};
  root.name = "Level One";
  root.sceneRoot = true;
  root.visible = false;
  root.position = {8.0F, 9.0F, 10.0F};
  root.rotation = {0.0F, 0.0F, 0.0F, 0.0F};
  root.scale = {2.0F, 3.0F, 4.0F};
  root.meshVisible = false;
  document.entities.push_back(root);
  Engine::SceneEntityDocument emptyEntity;
  emptyEntity.id = 2;
  emptyEntity.identityGuid = Engine::SceneGuidDocument{.high = 8, .low = 2};
  emptyEntity.parentGuid = root.identityGuid;
  emptyEntity.name = "Empty Entity";
  document.entities.push_back(emptyEntity);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("scene-root.scene.json", document, error)) << error;
  nlohmann::json saved;
  {
    std::ifstream input(project.Root() / "scene-root.scene.json", std::ios::binary);
    input >> saved;
  }
  const auto& savedRoot = saved.at("entities").at(0);
  EXPECT_FALSE(savedRoot.contains("visible"));
  EXPECT_FALSE(savedRoot.contains("position"));
  EXPECT_FALSE(savedRoot.contains("rotation"));
  EXPECT_FALSE(savedRoot.contains("scale"));
  EXPECT_FALSE(savedRoot.contains("render"));
  const auto loaded = assets.LoadScene("scene-root.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 2U);
  EXPECT_TRUE(loaded.document.entities[0].sceneRoot);
  EXPECT_EQ(loaded.document.entities[0].name, "Level One");
  EXPECT_TRUE(loaded.document.entities[0].visible);
  EXPECT_EQ(loaded.document.entities[0].position, (std::array<float, 3>{0.0F, 0.0F, 0.0F}));
  EXPECT_EQ(loaded.document.entities[0].rotation, (std::array<float, 4>{0.0F, 0.0F, 0.0F, 1.0F}));
  EXPECT_EQ(loaded.document.entities[0].scale, (std::array<float, 3>{1.0F, 1.0F, 1.0F}));
  EXPECT_FALSE(loaded.document.entities[1].sceneRoot);
  EXPECT_EQ(loaded.document.entities[1].parentGuid, root.identityGuid);
}

TEST(ScenePersistenceTests, LegacySceneRootTransformAndVisibilityAreIgnoredWithWarning) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  {
    std::ofstream legacy(project.Root() / "legacy-root.scene.json", std::ios::binary);
    legacy
        << R"({"schemaVersion":1,"unitsPerMeter":1,"entities":[{"id":1,"sceneRoot":true,"name":"Old Root","visible":false,"position":"obsolete","rotation":[0,0,0,0],"scale":[2,2,2],"render":{"visible":false}}]})";
  }

  const auto loaded = assets.LoadScene("legacy-root.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  const auto& root = loaded.document.entities.front();
  EXPECT_TRUE(root.sceneRoot);
  EXPECT_EQ(root.name, "Old Root");
  EXPECT_TRUE(root.visible);
  EXPECT_EQ(root.position, (std::array<float, 3>{0.0F, 0.0F, 0.0F}));
  EXPECT_EQ(root.rotation, (std::array<float, 4>{0.0F, 0.0F, 0.0F, 1.0F}));
  EXPECT_EQ(root.scale, (std::array<float, 3>{1.0F, 1.0F, 1.0F}));
  ASSERT_EQ(loaded.warnings.size(), 1U);
  EXPECT_NE(loaded.warnings.front().find("legacy scene root transform/visibility fields ignored"), std::string::npos);
}

TEST(ScenePersistenceTests, PersistsCameraResolutionAndUsesFullHdDefaultsForOlderScenes) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  Engine::SceneDocument document;
  Engine::SceneCameraDocument camera;
  camera.id = 7;
  camera.name = "Main View";
  camera.rotation = {0.0F, 0.70710677F, 0.0F, 0.70710677F};
  camera.scale = {1.2F, 1.3F, 1.4F};
  camera.outputWidth = 2560;
  camera.outputHeight = 1440;
  camera.priority = -4;
  camera.active = false;
  camera.ambientLightOverride =
      Engine::AmbientLightSettings{.Enabled = true, .Color = {0.2F, 0.4F, 0.6F}, .Intensity = 0.75F};
  camera.postProcessing = Engine::Ecs::CameraPostProcessing{
      .Effects = {Engine::Ecs::ColorGradingEffect{.Exposure = 1.25F, .Contrast = 0.8F, .Saturation = 1.4F},
                  Engine::Ecs::BloomEffect{.Threshold = 2.5F, .Intensity = 0.6F, .Radius = 12.0F, .Smooth = false},
                  Engine::Ecs::FxaaEffect{.Quality = Engine::Ecs::FxaaQuality::High, .EdgeThreshold = 0.2F}},
      .AmbientOcclusion = Engine::Ecs::ScreenSpaceAmbientOcclusionSettings{.Radius = 0.75F,
                                                                           .Intensity = 1.5F,
                                                                           .SampleCount = 32,
                                                                           .DepthBias = 0.04F}};
  document.cameras.push_back(camera);
  Engine::SceneEntityDocument mesh;
  mesh.id = 9;
  mesh.name = "Hidden Mesh";
  mesh.primitiveType = "cube";
  mesh.meshVisible = false;
  document.entities.push_back(mesh);
  Engine::SceneLightDocument light;
  light.id = 8;
  light.name = "Fill Light";
  light.position = {3.0F, 4.0F, 5.0F};
  light.rotation = {0.0F, 0.0F, 0.38268343F, 0.9238795F};
  light.scale = {2.0F, 2.0F, 2.0F};
  document.lights.push_back(light);

  std::string error;
  ASSERT_TRUE(assets.SaveScene("camera.scene.json", document, error)) << error;
  const auto loaded = assets.LoadScene("camera.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.cameras.size(), 1U);
  EXPECT_EQ(loaded.document.cameras.front().outputWidth, 2560U);
  EXPECT_EQ(loaded.document.cameras.front().outputHeight, 1440U);
  EXPECT_EQ(loaded.document.cameras.front().name, "Main View");
  EXPECT_EQ(loaded.document.cameras.front().rotation, camera.rotation);
  EXPECT_EQ(loaded.document.cameras.front().scale, camera.scale);
  EXPECT_EQ(loaded.document.cameras.front().priority, -4);
  EXPECT_FALSE(loaded.document.cameras.front().active);
  ASSERT_TRUE(loaded.document.cameras.front().ambientLightOverride.has_value());
  EXPECT_EQ(loaded.document.cameras.front().ambientLightOverride->Color, (std::array<float, 3>{0.2F, 0.4F, 0.6F}));
  EXPECT_FLOAT_EQ(loaded.document.cameras.front().ambientLightOverride->Intensity, 0.75F);
  ASSERT_TRUE(loaded.document.cameras.front().postProcessing.has_value());
  ASSERT_TRUE(loaded.document.cameras.front().postProcessing->AmbientOcclusion.has_value());
  EXPECT_FLOAT_EQ(loaded.document.cameras.front().postProcessing->AmbientOcclusion->Radius, 0.75F);
  EXPECT_FLOAT_EQ(loaded.document.cameras.front().postProcessing->AmbientOcclusion->Intensity, 1.5F);
  EXPECT_EQ(loaded.document.cameras.front().postProcessing->AmbientOcclusion->SampleCount, 32U);
  EXPECT_FLOAT_EQ(loaded.document.cameras.front().postProcessing->AmbientOcclusion->DepthBias, 0.04F);
  ASSERT_EQ(loaded.document.cameras.front().postProcessing->Effects.size(), 3U);
  const auto* grading =
      std::get_if<Engine::Ecs::ColorGradingEffect>(&loaded.document.cameras.front().postProcessing->Effects.front());
  ASSERT_NE(grading, nullptr);
  EXPECT_FLOAT_EQ(grading->Exposure, 1.25F);
  const auto* bloom =
      std::get_if<Engine::Ecs::BloomEffect>(&loaded.document.cameras.front().postProcessing->Effects[1]);
  ASSERT_NE(bloom, nullptr);
  EXPECT_FLOAT_EQ(bloom->Radius, 12.0F);
  EXPECT_FALSE(bloom->Smooth);
  const auto* fxaa =
      std::get_if<Engine::Ecs::FxaaEffect>(&loaded.document.cameras.front().postProcessing->Effects.back());
  ASSERT_NE(fxaa, nullptr);
  EXPECT_EQ(fxaa->Quality, Engine::Ecs::FxaaQuality::High);
  EXPECT_FLOAT_EQ(fxaa->EdgeThreshold, 0.2F);
  ASSERT_EQ(loaded.document.lights.size(), 1U);
  EXPECT_EQ(loaded.document.lights.front().name, "Fill Light");
  EXPECT_EQ(loaded.document.lights.front().position, light.position);
  EXPECT_EQ(loaded.document.lights.front().rotation, light.rotation);
  EXPECT_EQ(loaded.document.lights.front().scale, light.scale);
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  EXPECT_FALSE(loaded.document.entities.front().meshVisible);

  const auto legacyPath = project.Root() / "legacy-camera.scene.json";
  {
    std::ofstream legacy(legacyPath, std::ios::binary | std::ios::trunc);
    legacy
        << R"({"schemaVersion":1,"unitsPerMeter":1,"cameras":[{"id":9,"position":[0,0,0],"rotation":[0,0,0,1],"fovRadians":1,"nearPlane":0.1,"farPlane":100}]})";
  }
  const auto legacy = assets.LoadScene("legacy-camera.scene.json");
  ASSERT_TRUE(legacy) << legacy.error;
  ASSERT_EQ(legacy.document.cameras.size(), 1U);
  EXPECT_EQ(legacy.document.cameras.front().outputWidth, 1920U);
  EXPECT_EQ(legacy.document.cameras.front().outputHeight, 1080U);
  EXPECT_EQ(legacy.document.cameras.front().name, "Camera");
  EXPECT_EQ(legacy.document.cameras.front().scale, (std::array<float, 3>{1.0F, 1.0F, 1.0F}));
  EXPECT_EQ(legacy.document.cameras.front().priority, 0);
  EXPECT_TRUE(legacy.document.cameras.front().active);
  EXPECT_FALSE(legacy.document.cameras.front().ambientLightOverride.has_value());
  EXPECT_TRUE(legacy.document.ambientLight.Enabled);
  EXPECT_FLOAT_EQ(legacy.document.ambientLight.Intensity, 0.15F);

  const auto legacyEffectsPath = project.Root() / "legacy-camera-effects.scene.json";
  {
    std::ofstream legacyEffects(legacyEffectsPath, std::ios::binary | std::ios::trunc);
    legacyEffects
        << R"({"schemaVersion":1,"unitsPerMeter":1,"cameras":[{"id":10,"position":[0,0,0],"rotation":[0,0,0,1],"fovRadians":1,"nearPlane":0.1,"farPlane":100,"postProcessing":[{"type":"bloom","threshold":1,"intensity":0.5,"radius":4}]}]})";
  }
  const auto legacyEffects = assets.LoadScene("legacy-camera-effects.scene.json");
  ASSERT_TRUE(legacyEffects) << legacyEffects.error;
  ASSERT_EQ(legacyEffects.document.cameras.size(), 1U);
  ASSERT_TRUE(legacyEffects.document.cameras.front().postProcessing.has_value());
  EXPECT_FALSE(legacyEffects.document.cameras.front().postProcessing->AmbientOcclusion.has_value());
  ASSERT_EQ(legacyEffects.document.cameras.front().postProcessing->Effects.size(), 1U);
  EXPECT_TRUE(std::holds_alternative<Engine::Ecs::BloomEffect>(
      legacyEffects.document.cameras.front().postProcessing->Effects.front()));
  const auto* legacyBloom =
      std::get_if<Engine::Ecs::BloomEffect>(&legacyEffects.document.cameras.front().postProcessing->Effects.front());
  ASSERT_NE(legacyBloom, nullptr);
  EXPECT_TRUE(legacyBloom->Smooth);

  const auto legacyQualityPath = project.Root() / "legacy-camera-quality.scene.json";
  {
    std::ofstream legacyQuality(legacyQualityPath, std::ios::binary | std::ios::trunc);
    legacyQuality
        << R"({"schemaVersion":1,"unitsPerMeter":1,"cameras":[{"id":11,"position":[0,0,0],"rotation":[0,0,0,1],"fovRadians":1,"nearPlane":0.1,"farPlane":100,"ambientOcclusion":{"radius":0.5,"intensity":1},"postProcessing":[{"type":"fxaa"}]}]})";
  }
  const auto legacyQuality = assets.LoadScene("legacy-camera-quality.scene.json");
  ASSERT_TRUE(legacyQuality) << legacyQuality.error;
  ASSERT_TRUE(legacyQuality.document.cameras.front().postProcessing.has_value());
  ASSERT_TRUE(legacyQuality.document.cameras.front().postProcessing->AmbientOcclusion.has_value());
  EXPECT_EQ(legacyQuality.document.cameras.front().postProcessing->AmbientOcclusion->SampleCount, 16U);
  EXPECT_FLOAT_EQ(legacyQuality.document.cameras.front().postProcessing->AmbientOcclusion->DepthBias, 0.0F);
  const auto* legacyFxaa =
      std::get_if<Engine::Ecs::FxaaEffect>(&legacyQuality.document.cameras.front().postProcessing->Effects.front());
  ASSERT_NE(legacyFxaa, nullptr);
  EXPECT_EQ(legacyFxaa->Quality, Engine::Ecs::FxaaQuality::Medium);
  EXPECT_FLOAT_EQ(legacyFxaa->EdgeThreshold, 0.125F);
}

TEST(ScenePersistenceTests, FailedAtomicReplacementPreservesDestinationAndRemovesTemporaryFile) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  const auto destination = project.Root() / "blocked.scene.json";
  std::filesystem::create_directories(destination);
  const auto marker = destination / "preserve.txt";
  {
    std::ofstream output(marker, std::ios::binary | std::ios::trunc);
    output << "keep existing destination";
    ASSERT_TRUE(output.good());
  }

  Engine::SceneDocument document;
  std::string error;
  EXPECT_FALSE(assets.SaveScene("blocked.scene.json", document, error));
  EXPECT_NE(error.find("atomic replacement failed"), std::string::npos) << error;

  std::ifstream input(marker, std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()),
            "keep existing destination");
  for (const auto& entry : std::filesystem::directory_iterator(project.Root())) {
    EXPECT_FALSE(entry.path().filename().string().starts_with("blocked.scene.json.tmp."));
  }
}

TEST(ScenePersistenceTests, MalformedInputReturnsDiagnostic) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  {
    std::ofstream malformed(project.Root() / "bad.scene.json", std::ios::binary);
    malformed << "{not valid JSON";
  }

  const auto loaded = assets.LoadScene("bad.scene.json");
  EXPECT_FALSE(loaded);
  EXPECT_NE(loaded.error.find("bad.scene.json"), std::string::npos);
}

TEST(ScenePersistenceTests, ReportsMissingAndOutOfProjectScenePaths) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());

  const auto missing = assets.LoadScene("missing.scene.json");
  EXPECT_FALSE(missing);
  EXPECT_NE(missing.error.find("could not open scene file"), std::string::npos);

  const auto outside = assets.LoadScene("../outside.scene.json");
  EXPECT_FALSE(outside);
  EXPECT_NE(outside.error.find("outside the project root"), std::string::npos);
}

TEST(ScenePersistenceTests, MigratesLegacySpecularGlossinessBrdfToWorkflow) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  {
    std::ofstream scene(project.Root() / "legacy-material.scene.json", std::ios::binary);
    scene
        << R"({"schemaVersion":1,"unitsPerMeter":1.0,"entities":[{"id":1,"primitiveType":"cube","material":{"brdfModel":"specularGlossiness"}}]})";
  }

  const auto loaded = assets.LoadScene("legacy-material.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "ggx");
  EXPECT_EQ(loaded.document.entities.front().material->workflow, "specularGlossiness");
  ASSERT_EQ(loaded.warnings.size(), 1U);
  EXPECT_NE(loaded.warnings.front().find("migrated specularGlossiness"), std::string::npos);
}

TEST(ScenePersistenceTests, RejectsUnsupportedSchemaVersion) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  constexpr auto futureVersion = Engine::CurrentSceneSchemaVersion + 1U;
  {
    std::ofstream scene(project.Root() / "future-schema.scene.json", std::ios::binary);
    scene << "{\"schemaVersion\":" << futureVersion << ",\"unitsPerMeter\":1.0,\"entities\":[]}";
  }

  const auto loaded = assets.LoadScene("future-schema.scene.json");
  EXPECT_FALSE(loaded);
  EXPECT_NE(loaded.error.find("unsupported scene schema version " + std::to_string(futureVersion)), std::string::npos);
}

TEST(ScenePersistenceTests, RejectsMalformedEntityLightAndCameraFields) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  const auto checkRejected = [&assets, &project](const std::string& name, const std::string& json,
                                                 const std::string& expectedError) {
    {
      std::ofstream scene(project.Root() / name, std::ios::binary);
      scene << json;
    }
    const auto loaded = assets.LoadScene(name);
    EXPECT_FALSE(loaded) << name;
    EXPECT_NE(loaded.error.find(expectedError), std::string::npos) << name << ": " << loaded.error;
  };
  const auto root = [](const std::string& fields) {
    return "{\"schemaVersion\":1,\"unitsPerMeter\":1.0," + fields + "}";
  };

  checkRejected("entities-not-array.json", root("\"entities\":{}"), "entities must be an array");
  checkRejected("entity-not-object.json", root("\"entities\":[null]"), "entities[0] must be an object");
  checkRejected("invalid-entity-id.json", root("\"entities\":[{\"id\":0}]"), "id must be a unique positive integer");
  checkRejected("missing-entity-id.json", root("\"entities\":[{\"primitiveType\":\"cube\"}]"),
                "id must be a unique positive integer");
  checkRejected("string-entity-id.json", root("\"entities\":[{\"id\":\"1\",\"primitiveType\":\"cube\"}]"),
                "id must be a unique positive integer");
  checkRejected("duplicate-entity-id.json",
                root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\"},"
                     "{\"id\":1,\"primitiveType\":\"cube\"}]"),
                "id must be a unique positive integer");
  checkRejected("invalid-primitive.json", root("\"entities\":[{\"id\":1,\"primitiveType\":\"torus\"}]"),
                "primitiveType is unsupported");
  checkRejected("invalid-material.json", root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\",\"material\":[]}]"),
                "material must be an object");
  checkRejected("invalid-render.json", root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\",\"render\":true}]"),
                "render must be an object");
  checkRejected("zero-rotation.json",
                root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\","
                     "\"rotation\":[0,0,0,0]}]"),
                "rotation must be a non-zero quaternion");
  checkRejected("invalid-entity-name.json", root("\"entities\":[{\"id\":1,\"name\":7}]"),
                "entities[0].name must be a string");
  checkRejected("invalid-model-guid.json", root("\"entities\":[{\"id\":1,\"modelGuid\":\"bad\"}]"),
                "modelGuid is not a valid GUID");
  checkRejected("invalid-guid-format.json",
                root("\"entities\":[{\"id\":1,\"modelGuid\":\"111111111111111111111111111111111111\"}]"),
                "modelGuid is not a valid GUID");
  checkRejected("invalid-primitive-type.json", root("\"entities\":[{\"id\":1,\"primitiveType\":7}]"),
                "primitiveType must be a string or null");
  checkRejected("entity-has-two-assets.json",
                root("\"entities\":[{\"id\":1,\"modelGuid\":"
                     "\"11111111-1111-4111-8111-111111111111\",\"primitiveType\":\"cube\"}]"),
                "cannot specify both modelGuid and primitiveType");
  checkRejected("invalid-material-overrides.json",
                root("\"entities\":[{\"id\":1,\"modelGuid\":"
                     "\"11111111-1111-4111-8111-111111111111\",\"materialOverrides\":{}}]"),
                "materialOverrides must be an array");
  checkRejected("invalid-material-override.json",
                root("\"entities\":[{\"id\":1,\"modelGuid\":"
                     "\"11111111-1111-4111-8111-111111111111\",\"materialOverrides\":[[]]}]"),
                "material must be an object");
  checkRejected("invalid-position.json",
                root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\",\"position\":[0,1]}]"),
                "position must be an array of 3 numbers");
  checkRejected("invalid-scale.json",
                root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\",\"scale\":[1,\"x\",1]}]"),
                "scale contains a non-numeric value");
  checkRejected("invalid-render-property.json",
                root("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\","
                     "\"render\":{\"forceWireframe\":1}}]"),
                "render.forceWireframe must be boolean");
  checkRejected("lights-not-array.json", root("\"lights\":{}"), "lights must be an array");
  checkRejected("light-not-object.json", root("\"lights\":[null]"), "lights[0] must be an object");
  checkRejected("invalid-light-range.json",
                root("\"lights\":[{\"id\":1,\"type\":\"spot\",\"direction\":[0,-1,0],\"position\":[0,0,0],"
                     "\"color\":[1,1,1],\"intensity\":1,\"range\":0,"
                     "\"innerAngleDegrees\":0,\"outerAngleDegrees\":45,\"shadowBias\":0,"
                     "\"shadowNormalBias\":0,\"usePosition\":false,\"castShadows\":true}]"),
                "out-of-range light settings");
  const std::string validLight =
      R"({"id":1,"direction":[0,-1,0],"position":[0,0,0],"color":[1,1,1],"intensity":1,"range":10,"innerAngleDegrees":0,"outerAngleDegrees":45,"shadowBias":0,"shadowNormalBias":0,"usePosition":false,"castShadows":true})";
  const auto replaceField = [](std::string json, const std::string& oldValue, const std::string& newValue) {
    const size_t position = json.find(oldValue);
    EXPECT_NE(position, std::string::npos);
    if (position != std::string::npos)
      json.replace(position, oldValue.size(), newValue);
    return json;
  };
  const std::string validSpotLight =
      replaceField(validLight, "\"usePosition\":false", "\"type\":\"spot\",\"usePosition\":true");
  checkRejected("light-invalid-direction.json",
                root("\"lights\":[" + replaceField(validLight, "[0,-1,0]", "[0,0,0]") + "]"),
                "out-of-range light settings");
  checkRejected("light-negative-intensity.json",
                root("\"lights\":[" + replaceField(validLight, "\"intensity\":1", "\"intensity\":-1") + "]"),
                "out-of-range light settings");
  checkRejected(
      "light-invalid-cone.json",
      root("\"lights\":[" + replaceField(validSpotLight, "\"outerAngleDegrees\":45", "\"outerAngleDegrees\":-1") + "]"),
      "out-of-range light settings");
  checkRejected("light-negative-shadow-bias.json",
                root("\"lights\":[" + replaceField(validLight, "\"shadowBias\":0", "\"shadowBias\":-1") + "]"),
                "out-of-range light settings");
  checkRejected(
      "light-invalid-use-position.json",
      root("\"lights\":[" + replaceField(validLight, "\"usePosition\":false", "\"usePosition\":\"false\"") + "]"),
      "usePosition must be boolean");
  checkRejected("cameras-not-array.json", root("\"cameras\":{}"), "cameras must be an array");
  checkRejected("camera-not-object.json", root("\"cameras\":[null]"), "cameras[0] must be an object");
  checkRejected("invalid-camera-projection.json",
                root("\"cameras\":[{\"id\":1,\"position\":[0,0,0],\"rotation\":[0,0,0,1],"
                     "\"fovRadians\":0,\"nearPlane\":0.1,\"farPlane\":100}]"),
                "invalid projection or rotation values");
  const std::string validCamera =
      R"({"id":1,"position":[0,0,0],"rotation":[0,0,0,1],"fovRadians":1,"nearPlane":0.1,"farPlane":100})";
  checkRejected(
      "camera-zero-width.json",
      root("\"cameras\":[" + replaceField(validCamera, "\"farPlane\":100", "\"farPlane\":100,\"outputWidth\":0") + "]"),
      "positive 32-bit integer");
  checkRejected("camera-fractional-height.json",
                root("\"cameras\":[" +
                     replaceField(validCamera, "\"farPlane\":100", "\"farPlane\":100,\"outputHeight\":720.5") + "]"),
                "positive 32-bit integer");
  checkRejected("camera-near-plane.json",
                root("\"cameras\":[" + replaceField(validCamera, "\"nearPlane\":0.1", "\"nearPlane\":0") + "]"),
                "invalid projection or rotation values");
  checkRejected("camera-far-plane.json",
                root("\"cameras\":[" + replaceField(validCamera, "\"farPlane\":100", "\"farPlane\":0.05") + "]"),
                "invalid projection or rotation values");
  checkRejected("camera-zero-rotation.json",
                root("\"cameras\":[" + replaceField(validCamera, "[0,0,0,1]", "[0,0,0,0]") + "]"),
                "invalid projection or rotation values");
}

TEST(ScenePersistenceTests, WarnsForUnknownFieldsAndNormalizesUnsupportedNeuralMaterial) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  {
    std::ofstream scene(project.Root() / "unknown-fields.scene.json", std::ios::binary);
    scene
        << R"({"schemaVersion":1,"unitsPerMeter":1.0,"extraRoot":true,"entities":[{"id":1,"primitiveType":"cube","extraEntity":7,"material":{"brdfModel":"neural","extraMaterial":false}}]})";
  }

  const auto loaded = assets.LoadScene("unknown-fields.scene.json");
  ASSERT_TRUE(loaded) << loaded.error;
  ASSERT_EQ(loaded.document.entities.size(), 1U);
  ASSERT_TRUE(loaded.document.entities.front().material.has_value());
  EXPECT_EQ(loaded.document.entities.front().material->brdfModel, "ggx");
  ASSERT_EQ(loaded.warnings.size(), 4U);
  EXPECT_NE(loaded.warnings[0].find("extraRoot"), std::string::npos);
  EXPECT_NE(loaded.warnings[1].find("extraEntity"), std::string::npos);
  EXPECT_NE(loaded.warnings[2].find("extraMaterial"), std::string::npos);
  EXPECT_NE(loaded.warnings[3].find("unsupported neural BRDF"), std::string::npos);
}

TEST(ScenePersistenceTests, RejectsLegacyMaterialWithEntityNameAndReauthoringGuidance) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  {
    std::ofstream scene(project.Root() / "legacy-material.scene.json", std::ios::binary | std::ios::trunc);
    scene
        << R"({"schemaVersion":1,"unitsPerMeter":1.0,"entities":[{"id":1,"name":"Old brass","primitiveType":"cube","material":{"brdfModel":"legacy"}}]})";
  }
  const auto loaded = assets.LoadScene("legacy-material.scene.json");
  EXPECT_FALSE(loaded);
  EXPECT_NE(loaded.error.find("Old brass"), std::string::npos);
  EXPECT_NE(loaded.error.find("unsupported Legacy BRDF"), std::string::npos);
  EXPECT_NE(loaded.error.find("reauthor this material"), std::string::npos);
}

TEST(ScenePersistenceTests, RejectsInvalidSchemaAndMaterialValues) {
  TemporaryProject project;
  Engine::AssetManager assets(project.Root());
  const auto checkRejected = [&assets, &project](const std::string& name, const std::string& json,
                                                 const std::string& expectedError) {
    {
      std::ofstream scene(project.Root() / name, std::ios::binary | std::ios::trunc);
      scene << json;
    }
    const auto loaded = assets.LoadScene(name);
    EXPECT_FALSE(loaded) << name;
    EXPECT_NE(loaded.error.find(expectedError), std::string::npos) << name << ": " << loaded.error;
  };
  const auto sceneWith = [](const std::string& fields) {
    return "{\"schemaVersion\":1,\"unitsPerMeter\":1.0," + fields + "}";
  };
  const auto sceneWithMaterial = [&sceneWith](const std::string& material) {
    return sceneWith("\"entities\":[{\"id\":1,\"primitiveType\":\"cube\",\"material\":" + material + "}]");
  };

  checkRejected("root-array.json", "[]", "scene root must be an object");
  checkRejected("missing-schema.json", "{\"unitsPerMeter\":1.0}", "schemaVersion must be an unsigned integer");
  checkRejected("signed-schema.json", "{\"schemaVersion\":-1,\"unitsPerMeter\":1.0}",
                "schemaVersion must be an unsigned integer");
  checkRejected("bad-coordinate-system.json", sceneWith("\"coordinateSystem\":\"left-handed\""),
                "coordinateSystem must be 'right-handed-y-up'");
  checkRejected("zero-units.json", "{\"schemaVersion\":1,\"unitsPerMeter\":0}", "unitsPerMeter must be positive");

  checkRejected("bad-material-array.json", sceneWithMaterial("{\"baseColor\":[1,2]}"),
                "baseColor must be an array of 4 numbers");
  checkRejected("bad-material-array-type.json", sceneWithMaterial("{\"baseColor\":\"red\"}"),
                "baseColor must be an array of 4 numbers");
  checkRejected("bad-material-array-value.json", sceneWithMaterial("{\"baseColor\":[1,\"red\",0,1]}"),
                "baseColor contains a non-numeric value");
  checkRejected("bad-material-float-range.json", sceneWithMaterial("{\"baseColor\":[1e40,0,0,1]}"),
                "baseColor contains a non-finite or unrepresentable value");
  checkRejected("bad-material-number.json", sceneWithMaterial("{\"metallic\":\"high\"}"), "metallic must be numeric");
  checkRejected("bad-material-number-range.json", sceneWithMaterial("{\"metallic\":1e40}"),
                "metallic contains a non-finite or unrepresentable value");
  checkRejected("bad-material-gtr-gamma-low.json", sceneWithMaterial("{\"brdfModel\":\"gtr\",\"gtrGamma\":0.9}"),
                "out-of-range BRDF settings");
  checkRejected("bad-material-gtr-gamma-high.json", sceneWithMaterial("{\"brdfModel\":\"gtr\",\"gtrGamma\":8.1}"),
                "out-of-range BRDF settings");
  checkRejected("bad-material-brdf-type.json", sceneWithMaterial("{\"brdfModel\":7}"), "brdfModel must be a string");
  checkRejected("bad-material-brdf-value.json", sceneWithMaterial("{\"brdfModel\":\"phong\"}"),
                "brdfModel has an unsupported value");
  checkRejected("bad-material-workflow.json", sceneWithMaterial("{\"workflow\":\"unknown\"}"),
                "workflow has an unsupported value");
  checkRejected("bad-material-specular-mode.json", sceneWithMaterial("{\"specularMode\":\"unknown\"}"),
                "specularMode has an unsupported value");
  checkRejected("bad-material-alpha-mode.json", sceneWithMaterial("{\"alphaMode\":\"unknown\"}"),
                "alphaMode has an unsupported value");
  checkRejected("bad-material-alpha-cutoff.json", sceneWithMaterial("{\"alphaCutoff\":1.5}"),
                "alphaCutoff must be within [0, 1]");
  checkRejected("bad-material-metallic.json", sceneWithMaterial("{\"metallic\":1.5}"), "out-of-range BRDF settings");
  checkRejected("bad-material-color.json", sceneWithMaterial("{\"baseColor\":[1.5,0,0,1]}"),
                "baseColor values must be within [0, 1]");
  checkRejected("bad-material-emissive.json", sceneWithMaterial("{\"emissive\":[0,-1,0]}"),
                "emissive values must be non-negative");
  checkRejected("bad-material-f0.json", sceneWithMaterial("{\"specularF0\":[0,1.5,0]}"),
                "specularF0 values must be within [0, 1]");
  checkRejected("bad-material-guid.json", sceneWithMaterial("{\"baseColorTextureGuid\":\"not-a-guid\"}"),
                "baseColorTextureGuid is not a valid GUID");
  checkRejected("bad-material-guid-type.json", sceneWithMaterial("{\"normalTextureGuid\":5}"),
                "normalTextureGuid must be a GUID string or null");
}

} // namespace
