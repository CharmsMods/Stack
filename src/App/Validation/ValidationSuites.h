#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

namespace Stack::Validation {
bool ValidateRawGalleryOpen(const std::string& rawPath, const std::string& scratchPath, bool persistenceChecks = false,
    bool nodeTransitionChecks = false, bool halationChecks = false);
bool ValidateGalleryBurst(const std::string& fixture, const std::string& scratchPath);
bool ValidateGalleryDenoise(const std::string& rawPath, const std::string& scratchPath);
bool ValidateBracketingDepth(int argc,char** argv);
bool ValidateBracketingNodeSurface(int argc, char** argv);
bool ValidateBracketingContributionUi(const std::filesystem::path& savedProjectJson,
    const std::filesystem::path& outputImage);

bool ValidateRawZoneAreaPipeline();
bool ValidateRawGradingScopes();
bool ValidateRawGradingScopeGpu();
bool ValidateRawLabColorWheel();
bool ValidateRawDecodeCancellation(const std::string& path);
bool ValidateToneCurveAutoIntegration();
bool ValidateNodeMathPhase4Integration();
bool ValidateNodeMathPhase5Integration();
bool ValidateGraphModularity(const std::string& outputFolder);
bool ValidateNodeMathPhase6Integration(bool calibrationOnly = false, bool transactionsOnly = false, bool framingOnly = false);
bool ValidateEditorGraphTransactions();
bool ValidateProjectWorkspaces(const std::string& projectPath);
bool ValidateMultiSourceProjectFoundation();
bool ValidateMfdProjectFoundation();
bool ValidateMfdPhase0Contracts();
bool ValidateMfdPhase1Preparation();
bool ValidateMfdPhase2NoiseModel();
bool ValidateMfdPhase3SameCfaSampler();
bool ValidateMfdPhase4GlobalRegistration();
bool ValidateMfdPhase5LocalMotion();
bool ValidateMfdPhase6Reliability();
bool ValidateMfdPhase7Fusion();
bool ValidateMfdPhase8Streaming();
bool ValidateMfdPhase9Evaluation(int argc, char** argv);
bool ValidateMfdCorpusIntake();
bool WriteMfdCorpusIntakeTemplate(
    const std::string& outputPath,
    std::string* errorMessage = nullptr);
bool LockMfdCorpusDefinition(
    const std::string& definitionPath,
    const std::string& outputPath,
    std::string* errorMessage = nullptr);
bool RunMfdCorpusEntry(
    const std::string& definitionPath,
    const std::string& sampleId,
    const std::string& outputDirectory,
    std::uint64_t memoryBudgetBytes,
    std::uint32_t workerCount,
    const std::string& backendId,
    const std::string& alignmentModeId,
    std::string* errorMessage = nullptr);
bool ValidateMfdEndToEndProcessor();
bool ValidateHdrContractsAndOverrange();
bool ValidateHdrCalibrationAndMixedIso();
bool ValidateHdrTranslationAndFusion();
bool ValidateHdrProjectFoundation();
bool ValidateHdrEndToEndProcessor();
bool ValidateManualHdrFusion();
bool ValidateHdrGpuFusion();
bool ValidateUnifiedMultiFrameContracts();
bool ValidateUnifiedMultiFramePhase0();
bool ValidateUnifiedMultiFrameEstimator();
bool ValidateUnifiedMultiFramePreparedTiles();
bool ValidateSharedBurstV1();
bool ValidateSharedBurstEndToEndProcessor();
bool ValidateSharedBurstGpuFusion();
bool ValidateRawRgbDenoiseGpuShaders();
bool WriteNodeSocketCatalog(const std::string& outputPath, std::string* errorMessage = nullptr);
bool ValidateDevelopAutoSolveBehavior();
bool ValidateDevelopNodeSmoke();
bool ValidateDevelopRealRawSmoke(int rawArgCount, char** rawArgs);
bool ValidateFFmpegProvider();
bool ValidateRawWorkspaceLoadingSmoke(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointAnnotationCheck(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointConstantReviewCheck(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointEditorStateHandoff();
bool ValidateRawStartingPointRecords(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointRecordSummary(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointStageEvidenceCheck(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointValidationGates(int rawArgCount, char** rawArgs);
bool ValidateRawStartingPointValidationWorkflow(int rawArgCount, char** rawArgs);
bool ValidateRawEvidenceFoundation(int rawArgCount, char** rawArgs);
bool ValidateRenderedFeatureFoundation(int rawArgCount, char** rawArgs);
bool ValidatePreciseCandidateSurfaces(int rawArgCount, char** rawArgs);
bool ValidateRawOptimizerBenchmarks(int rawArgCount, char** rawArgs);
bool ValidatePreciseDryRun(int rawArgCount, char** rawArgs);
bool ValidatePreciseIntegration(int rawArgCount, char** rawArgs);

} // namespace Stack::Validation
