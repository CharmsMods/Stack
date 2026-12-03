#include "BurstEngine/Protocol.h"
namespace Stack::Validation { bool ValidateBracketScratch(); int BracketScratchChild(const std::filesystem::path&,HANDLE); }
namespace Stack::Validation { bool ValidateColorWarpMove(); bool ValidateInterpretation(const std::filesystem::path&); }
#include "App/Validation/Suites/GraphRenderingValidation.h"
#include "App/Validation/ValidationCommandRunner.h"

#include "App/Validation/ValidationSuites.h"
#include "App/settings/AppearanceTheme.h"
#include "Editor/LayerRegistry.h"

#include <cstring>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>
#include <filesystem>

namespace Stack::Validation { bool ValidateBracketing(); bool ValidateBracketingUi(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateBracketingWorkflow(int,char**,bool=false,unsigned=2,bool=false); }
namespace Stack::Validation { bool ValidateProjectStageState(int,char**); }
namespace Stack::Validation { bool ValidateAutoBracket(int,char**); }
namespace Stack::Validation { bool ValidateAutoBracketReopen(const std::filesystem::path&); }
namespace Stack::Validation { bool DiagnoseBracketingProject(int,char**); }
namespace Stack::Validation { bool ValidateSuperResolution(int,char**); bool ValidateHdrDisplay(int,char**); bool ValidateHdrGallery(const char*); }
namespace Stack::Validation { bool ValidateHdrGraphExport(const char*,const char*); }
namespace Stack::Validation { bool ValidateColorCalibration(int, char**); }
namespace Stack::Validation { bool ValidateFilmGrain(); }
namespace Stack::Validation { bool ValidateGalleryDiscoveryLayout(const std::string&, const std::string&, bool); bool ValidateClosetGallery(const std::string&, const std::string&, const std::string&, bool, bool); bool ValidateGalleryTrash(const std::filesystem::path&); bool ValidateProjectGallery(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateImmediateGalleryOpen(const std::string&, const std::string&); }
namespace Stack::Validation { bool ValidateConcurrentBracketing(const std::filesystem::path&, const std::filesystem::path&); }
namespace Stack::Validation { bool ValidatePanorama(int,char**); }
namespace Stack::Validation { bool ValidateBurstWorker(const std::filesystem::path&,const std::filesystem::path&,bool); }
namespace Stack::Validation { bool ValidateBurstParity(const std::filesystem::path&, const std::filesystem::path&, const std::filesystem::path&, const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateLocalEvExposureOrder(const std::filesystem::path&, const std::filesystem::path&, bool); }
namespace Stack::Validation { bool ValidateToneDetail(const std::filesystem::path&, const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateRawLayers(const std::filesystem::path&); bool ValidateClosetEditing(const std::filesystem::path&, const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateRawGraphEditing(const std::filesystem::path& input = {}); }
namespace Stack::Validation { bool ValidateBracketMaskResult(int,char**); }
namespace Stack::Validation { bool ValidateMaskAuthoringView(const std::filesystem::path& input); }
namespace Stack::Validation { bool ValidateRawAssetCapture(const std::filesystem::path& input); }
namespace Stack::Validation { bool ValidateRawGraphCanvas(bool keyboardOnly); bool ValidateViewControlsPanel(const std::filesystem::path&,bool=false); }
namespace Stack::Validation { bool ValidateGraphNodeNotes(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateGraphChannelOutputs(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateSettingsDefaults(const std::filesystem::path&, bool); }

namespace Stack::Validation { bool ValidateDemosaicing(const std::filesystem::path&,const std::filesystem::path&); }

namespace Stack::Validation { bool ValidateMaskAuthoring(const std::filesystem::path&,const std::filesystem::path&,const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateSharedCurves(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateTonalSliderInteractions(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateSidePanelSliders(const std::filesystem::path&); }
namespace Stack::Validation { bool ValidateGlassMaterial(const std::filesystem::path&); }

namespace {
void BurstDiagnosticsUnavailable(int& exitCode) {
    std::cerr << "This engine-internal check is preserved in StackBurstDiagnostics.exe. "
        "Configure a separate build tree with -DSTACK_BUILD_BURST_DIAGNOSTICS=ON, "
        "then run the same arguments there. Shipping Stack.exe uses StackBurst.exe for processing.\n";
    exitCode = 109;
}
}

bool TryRunValidationCommand(int argc, char** argv, int& exitCode) {
    if ((argc==2 || argc==3) && std::strcmp(argv[1],"--validate-glass-material")==0) {
        exitCode=Stack::Validation::ValidateGlassMaterial(argc==3?std::filesystem::u8path(argv[2]):std::filesystem::path("_workspace/validation/glass"))?0:117;
        return true;
    }
    if ((argc==2 || argc==3) && std::strcmp(argv[1],"--validate-side-panel-sliders")==0) {
        exitCode=Stack::Validation::ValidateSidePanelSliders(argc==3?std::filesystem::u8path(argv[2]):std::filesystem::path{})?0:116;
        return true;
    }
    if(argc==3 && std::strcmp(argv[1],"--validate-graph-channel-outputs")==0) {
        exitCode=Stack::Validation::ValidateGraphChannelOutputs(std::filesystem::u8path(argv[2]))?0:115;return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-graph-node-notes") == 0) {
        exitCode = Stack::Validation::ValidateGraphNodeNotes(std::filesystem::u8path(argv[2])) ? 0 : 114;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-bracket-scratch-child") == 0) {
        exitCode=Stack::Validation::BracketScratchChild(std::filesystem::u8path(argv[2]),
            reinterpret_cast<HANDLE>(std::stoull(argv[3])));return true;
    }
    if (argc == 2 && std::strcmp(argv[1], "--validate-bracket-scratch") == 0) {
        exitCode=Stack::Validation::ValidateBracketScratch()?0:126;return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-settings-defaults") == 0) {
        if ((argc != 3 && argc != 4) || (argc == 4 && std::strcmp(argv[3], "--reload") != 0)) {
            std::cerr << "Usage: Stack.exe --validate-settings-defaults <new-output-folder> [--reload]\n";
            exitCode = 112;
            return true;
        }
        exitCode = Stack::Validation::ValidateSettingsDefaults(std::filesystem::u8path(argv[2]), argc == 4) ? 0 : 112;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-burst-parity") == 0) {
        if (argc != 5 && argc != 6) {
            std::cerr << "Usage: Stack.exe --validate-burst-parity <input-folder> <standalone.dng> <new-output-folder> [standalone-report.json]\n";
            exitCode = 111;
            return true;
        }
        exitCode = Stack::Validation::ValidateBurstParity(std::filesystem::u8path(argv[2]),
            std::filesystem::u8path(argv[3]), std::filesystem::u8path(argv[4]),
            argc == 6 ? std::filesystem::u8path(argv[5]) : std::filesystem::path{}) ? 0 : 111;
        return true;
    }
    if (argc == 4 && (std::strcmp(argv[1], "--validate-burst-worker") == 0 ||
        std::strcmp(argv[1], "--validate-burst-combining-cancellation") == 0)) {
        exitCode = Stack::Validation::ValidateBurstWorker(
            std::filesystem::u8path(argv[2]), std::filesystem::u8path(argv[3]),
            std::strcmp(argv[1], "--validate-burst-combining-cancellation") == 0) ? 0 : 110;
        return true;
    }
    if (argc >= 5 && std::strcmp(argv[1], "--validate-bracketing-node-surface") == 0) {
        exitCode = Stack::Validation::ValidateBracketingNodeSurface(argc - 2, argv + 2) ? 0 : 97;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-bracketing-contribution-ui") == 0) {
        exitCode = Stack::Validation::ValidateBracketingContributionUi(argv[2],argv[3]) ? 0 : 98;
        return true;
    }
    if ((argc == 2 || argc == 3) && std::strcmp(argv[1], "--validate-tonal-sliders") == 0) {
        exitCode = Stack::Validation::ValidateTonalSliderInteractions(
            argc == 3 ? std::filesystem::u8path(argv[2]) : std::filesystem::path{}) ? 0 : 94;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-raw-node-transitions") == 0) {
        exitCode = Stack::Validation::ValidateRawGalleryOpen(argv[2], argv[3], false, true) ? 0 : 93;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-raw-project-persistence") == 0) {
        exitCode = Stack::Validation::ValidateRawGalleryOpen(argv[2], argv[3], true) ? 0 : 93;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-immediate-gallery-open") == 0) {
        exitCode = Stack::Validation::ValidateImmediateGalleryOpen(argv[2], argv[3]) ? 0 : 93;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-gallery-burst") == 0) {
        exitCode = Stack::Validation::ValidateGalleryBurst(argv[2], argv[3]) ? 0 : 93;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-gallery-denoise") == 0) {
        exitCode = Stack::Validation::ValidateGalleryDenoise(argv[2], argv[3]) ? 0 : 93;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-raw-gallery-open") == 0) {
        exitCode = Stack::Validation::ValidateRawGalleryOpen(argv[2], argv[3]) ? 0 : 93;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-raw-gallery-halation") == 0) {
        exitCode = Stack::Validation::ValidateRawGalleryOpen(argv[2], argv[3], false, false, true) ? 0 : 93;
        return true;
    }
    if(argc==5 && std::strcmp(argv[1],"--validate-mask-authoring")==0){
        exitCode=Stack::Validation::ValidateMaskAuthoring(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]),std::filesystem::u8path(argv[4]))?0:92;return true;
    }
    if(argc==3 && std::strcmp(argv[1],"--validate-shared-curves")==0) {
        exitCode=Stack::Validation::ValidateSharedCurves(std::filesystem::u8path(argv[2]))?0:92;return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-interpretation") == 0) {
        exitCode=Stack::Validation::ValidateInterpretation(std::filesystem::u8path(argv[2]))?0:91;return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-demosaicing") == 0) {
        exitCode=Stack::Validation::ValidateDemosaicing(std::filesystem::u8path(argv[2]),std::filesystem::u8path(argv[3]))?0:91;
        return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-mask-authoring-view") == 0) {
        exitCode = Stack::Validation::ValidateMaskAuthoringView(std::filesystem::u8path(argv[2])) ? 0 : 89;
        return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-raw-asset-capture") == 0) {
        exitCode = Stack::Validation::ValidateRawAssetCapture(std::filesystem::u8path(argv[2])) ? 0 : 89;
        return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-raw-floating-tools") == 0) {
        exitCode = Stack::Validation::ValidateRawGraphEditing(std::filesystem::u8path(argv[2])) ? 0 : 89;
        return true;
    }
    if (argc == 2 && std::strcmp(argv[1], "--validate-raw-graph-editing") == 0) {
        exitCode = Stack::Validation::ValidateRawGraphEditing() ? 0 : 89;
        return true;
    }
    if(argc==2 && std::strcmp(argv[1],"--validate-tilt-shift-controls")==0) {
        exitCode=Stack::Validation::ValidateViewControlsPanel({},true)?0:89;return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-view-controls-panel") == 0) {
        exitCode=Stack::Validation::ValidateViewControlsPanel(std::filesystem::u8path(argv[2])) ? 0 : 89;
        return true;
    }
    if ((argc == 2 || (argc == 3 && std::strcmp(argv[2], "--keyboard-only") == 0)) &&
        std::strcmp(argv[1], "--validate-raw-graph-canvas") == 0) {
        exitCode = Stack::Validation::ValidateRawGraphCanvas(argc == 3) ? 0 : 89;
        return true;
    }
    if ((argc == 4 || (argc == 5 && std::strcmp(argv[4], "--full-resolution-protection") == 0)) &&
        std::strcmp(argv[1], "--validate-local-ev-exposure-order") == 0) {
        exitCode = Stack::Validation::ValidateLocalEvExposureOrder(std::filesystem::u8path(argv[2]),
            std::filesystem::u8path(argv[3]), argc == 5) ? 0 : 90;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-tone-detail") == 0) {
        exitCode = Stack::Validation::ValidateToneDetail(argv[2], argv[3]) ? 0 : 90;
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1],"--validate-closet-editing")==0) {
        exitCode=Stack::Validation::ValidateClosetEditing(argv[2],argv[3]) ? 0 : 91;
        return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-raw-layers") == 0) {
        exitCode = Stack::Validation::ValidateRawLayers(argv[2]) ? 0 : 89;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-panorama") == 0) {
#if STACK_BUILD_BURST_DIAGNOSTICS
        exitCode = Stack::Validation::ValidatePanorama(argc - 2, argv + 2) ? 0 : 88;
#else
        BurstDiagnosticsUnavailable(exitCode); return true;
#endif
        return true;
    }
    if (argc == 4 && std::strcmp(argv[1], "--validate-concurrent-bracketing") == 0) {
        exitCode = Stack::Validation::ValidateConcurrentBracketing(argv[2], argv[3]) ? 0 : 87;
        return true;
    }
    if (argc == 5 && std::strcmp(argv[1], "--validate-gallery-discovery-layout") == 0) {
        const bool grid = std::strcmp(argv[4], "grid") == 0;
        exitCode = (grid || std::strcmp(argv[4], "filmstrip") == 0) &&
            Stack::Validation::ValidateGalleryDiscoveryLayout(argv[2], argv[3], grid) ? 0 : 93;
        return true;
    }
    const bool checkAutoIntake = argc == 5 && std::strcmp(argv[1], "--validate-gallery-auto-intake") == 0;
    const bool jumpOnly = argc == 4 && std::strcmp(argv[1], "--validate-gallery-jump") == 0;
    if (jumpOnly || checkAutoIntake || (argc >= 3 && argc <= 5 && std::strcmp(argv[1], "--validate-closet-gallery") == 0)) {
        exitCode=Stack::Validation::ValidateClosetGallery(argv[2], argc >= 4 ? argv[3] : "", argc == 5 ? argv[4] : "", checkAutoIntake, jumpOnly) ? 0 : 93;
        return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-gallery-trash") == 0) {
        exitCode = Stack::Validation::ValidateGalleryTrash(argv[2]) ? 0 : 86;
        return true;
    }
    if (argc == 3 && std::strcmp(argv[1], "--validate-project-gallery") == 0) {
        exitCode = Stack::Validation::ValidateProjectGallery(argv[2]) ? 0 : 86;
        return true;
    }
    if (argc == 2 && std::strcmp(argv[1], "--validate-film-grain") == 0) {
        exitCode = Stack::Validation::ValidateFilmGrain() ? 0 : 1;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-color-warp-move") == 0) {
        exitCode=Stack::Validation::ValidateColorWarpMove()?0:125;return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-color-calibration") == 0) {
        exitCode = Stack::Validation::ValidateColorCalibration(argc - 2, argv + 2) ? 0 : 85;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-project-workspaces") == 0) {
        if (argc > 3) {
            std::cerr << "Usage: Stack.exe --validate-project-workspaces [existing-project.stack | --auto-only | --saves-only | --film-grain]\n";
            exitCode = 84;
        } else {
            exitCode = Stack::Validation::ValidateProjectWorkspaces(argc == 3 ? argv[2] : "") ? 0 : 84;
        }
        return true;
    }
    if(argc==3&&std::strcmp(argv[1],"--validate-auto-bracket-reopen")==0) {
        exitCode=Stack::Validation::ValidateAutoBracketReopen(argv[2])?0:83;return true;
    }
    if((argc==7||argc==8)&&std::strcmp(argv[1],"--validate-auto-bracket")==0) {
        exitCode=Stack::Validation::ValidateAutoBracket(argc-2,argv+2)?0:83;return true;
    }
    if(argc==3&&std::strcmp(argv[1],"--validate-hdr-gallery")==0) {
        exitCode=Stack::Validation::ValidateHdrGallery(argv[2])?0:82;return true;
    }
    if(argc==4&&std::strcmp(argv[1],"--validate-hdr-graph-export")==0) {
        exitCode=Stack::Validation::ValidateHdrGraphExport(argv[2],argv[3])?0:82;return true;
    }
    if(argc>1&&std::strcmp(argv[1],"--validate-hdr-display")==0) {
        exitCode=Stack::Validation::ValidateHdrDisplay(argc-2,argv+2)?0:82;return true;
    }
    if (argc == 5 && std::strcmp(argv[1], "--validate-project-stage-state") == 0) {
        exitCode = Stack::Validation::ValidateProjectStageState(argc - 2, argv + 2) ? 0 : 81;
        return true;
    }
    if(argc>3&&std::strcmp(argv[1],"--validate-bracketing-sr1-workflow")==0) {
        exitCode=Stack::Validation::ValidateBracketingWorkflow(argc-2,argv+2,true,1)?0:78;return true;
    }
    if(argc>3&&std::strcmp(argv[1],"--validate-bracketing-sr-workflow")==0) {
        exitCode=Stack::Validation::ValidateBracketingWorkflow(argc-2,argv+2,true)?0:78;return true;
    }
    if(argc>2&&std::strcmp(argv[1],"--validate-super-resolution")==0) {
#if STACK_BUILD_BURST_DIAGNOSTICS
        exitCode=Stack::Validation::ValidateSuperResolution(argc-2,argv+2)?0:77;return true;
#else
        BurstDiagnosticsUnavailable(exitCode); return true;
#endif
    }
    if (argc > 3 && std::strcmp(argv[1], "--diagnose-bracketing-project") == 0) {
#if STACK_BUILD_BURST_DIAGNOSTICS
        exitCode = Stack::Validation::DiagnoseBracketingProject(argc-2,argv+2) ? 0 : 76;
#else
        BurstDiagnosticsUnavailable(exitCode); return true;
#endif
        return true;
    }
    if (argc > 4 && std::strcmp(argv[1], "--validate-closet-bracket") == 0) {
        exitCode = Stack::Validation::ValidateBracketingWorkflow(argc-2,argv+2,false,2,true) ? 0 : 75;
        return true;
    }
    if (argc > 3 && std::strcmp(argv[1], "--validate-bracketing-workflow") == 0) {
        exitCode = Stack::Validation::ValidateBracketingWorkflow(argc-2,argv+2) ? 0 : 75;
        return true;
    }
    if (argc > 2 && std::strcmp(argv[1], "--validate-bracketing-ui") == 0) {
#if STACK_BUILD_BURST_DIAGNOSTICS
        exitCode = Stack::Validation::ValidateBracketingUi(argv[2]) ? 0 : 74;
#else
        BurstDiagnosticsUnavailable(exitCode); return true;
#endif
        return true;
    }
    if(argc==5 && std::strcmp(argv[1],"--validate-bracket-mask-result")==0) {
        exitCode=Stack::Validation::ValidateBracketMaskResult(argc-2,argv+2)?0:80;return true;
    }
    if (argc > 2 && std::strcmp(argv[1], "--validate-bracketing-depth") == 0) {
#if STACK_BUILD_BURST_DIAGNOSTICS
        exitCode=Stack::Validation::ValidateBracketingDepth(argc-2,argv+2)?0:80;return true;
#else
        BurstDiagnosticsUnavailable(exitCode); return true;
#endif
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-bracketing") == 0) {
#if STACK_BUILD_BURST_DIAGNOSTICS
        exitCode = Stack::Validation::ValidateBracketing() ? 0 : 73;
#else
        BurstDiagnosticsUnavailable(exitCode); return true;
#endif
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-zone-areas") == 0) {
        exitCode = Stack::Validation::ValidateRawZoneAreaPipeline() ? 0 : 72;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-graph-rendering") == 0) {
        const bool projectOwnershipOnly = argc == 3 &&
            std::strcmp(argv[2], "--project-ownership") == 0;
        const bool viewportPreviewOnly = argc == 3 &&
            std::strcmp(argv[2], "--viewport-preview") == 0;
        if (argc != 2 && !projectOwnershipOnly && !viewportPreviewOnly) {
            std::cerr << "Usage: Stack.exe --validate-graph-rendering [--project-ownership|--viewport-preview]\n";
            exitCode = 71;
        } else {
            exitCode = Stack::Validation::ValidateGraphRendering(projectOwnershipOnly,viewportPreviewOnly) ? 0 : 71;
        }
        return true;
    }
    if (argc > 2 && std::strcmp(argv[1], "--validate-raw-decode-cancellation") == 0) {
        exitCode = Stack::Validation::ValidateRawDecodeCancellation(argv[2]) ? 0 : 70;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-grading-scopes") == 0) {
        exitCode = Stack::Validation::ValidateRawGradingScopes() ? 0 : 69;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-appearance-settings") == 0) {
        std::string error;
        if (!StackAppearance::ValidateConnectionPresentationAppearancePersistence(&error)) {
            std::cerr << "Appearance settings validation failed: " << error << std::endl;
            exitCode = 45;
            return true;
        }
        std::cout << "Appearance settings validation passed." << std::endl;
        exitCode = 0;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-layer-registry") == 0) {
        std::vector<std::string> errors;
        if (!LayerRegistry::ValidateRegistry(&errors)) {
            for (const std::string& error : errors) {
                std::cerr << "LayerRegistry validation failed: " << error << std::endl;
            }
            exitCode = 2;
            return true;
        }

        std::cout << "LayerRegistry validation passed." << std::endl;
        exitCode = 0;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-multi-source-projects") == 0) {
        exitCode = Stack::Validation::ValidateMultiSourceProjectFoundation() ? 0 : 28;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-project-foundation") == 0) {
        exitCode = Stack::Validation::ValidateMfdProjectFoundation() ? 0 : 29;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase0") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase0Contracts() ? 0 : 30;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase1") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase1Preparation() ? 0 : 31;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase2") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase2NoiseModel() ? 0 : 32;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase3") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase3SameCfaSampler() ? 0 : 33;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase4") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase4GlobalRegistration() ? 0 : 34;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase5") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase5LocalMotion() ? 0 : 35;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase6") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase6Reliability() ? 0 : 36;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase7") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase7Fusion() ? 0 : 37;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase8") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase8Streaming() ? 0 : 38;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-phase9") == 0) {
        exitCode = Stack::Validation::ValidateMfdPhase9Evaluation(
            argc - 2, argv + 2) ? 0 : 39;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-corpus-intake") == 0) {
        exitCode = Stack::Validation::ValidateMfdCorpusIntake() ? 0 : 40;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--write-mfd-corpus-template") == 0) {
        if (argc != 3) {
            std::cerr << "Usage: Stack.exe --write-mfd-corpus-template <absolute-output-json>" << std::endl;
            exitCode = 41;
            return true;
        }
        std::string error;
        if (!Stack::Validation::WriteMfdCorpusIntakeTemplate(argv[2], &error)) {
            std::cerr << "MFD corpus template generation failed: " << error << std::endl;
            exitCode = 41;
            return true;
        }
        std::cout << "MFD corpus template written to " << argv[2] << std::endl;
        exitCode = 0;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--lock-mfd-corpus") == 0) {
        if (argc != 5 || std::strcmp(argv[3], "--output") != 0) {
            std::cerr << "Usage: Stack.exe --lock-mfd-corpus <absolute-definition-json> --output <absolute-report-json>" << std::endl;
            exitCode = 42;
            return true;
        }
        std::string error;
        if (!Stack::Validation::LockMfdCorpusDefinition(
                argv[2], argv[4], &error)) {
            std::cerr << "MFD corpus locking failed: " << error << std::endl;
            exitCode = 42;
            return true;
        }
        std::cout << "MFD corpus locked; report written to " << argv[4] << std::endl;
        exitCode = 0;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-mfd-end-to-end") == 0) {
        exitCode = Stack::Validation::ValidateMfdEndToEndProcessor() ? 0 : 43;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-hdr-contracts") == 0) {
        exitCode = Stack::Validation::ValidateHdrContractsAndOverrange() ? 0 : 46;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-hdr-calibration") == 0) {
        exitCode = Stack::Validation::ValidateHdrCalibrationAndMixedIso() ? 0 : 47;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-hdr-translation") == 0) {
        exitCode = Stack::Validation::ValidateHdrTranslationAndFusion() ? 0 : 48;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-hdr-project-foundation") == 0) {
        exitCode = Stack::Validation::ValidateHdrProjectFoundation() ? 0 : 49;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-manual-hdr-fusion") == 0) {
        exitCode = Stack::Validation::ValidateManualHdrFusion() ? 0 : 68;
        return true;
    }
    if (argc > 1 && std::strcmp(argv[1], "--validate-hdr-end-to-end") == 0) {
        exitCode = Stack::Validation::ValidateHdrEndToEndProcessor() ? 0 : 50;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-hdr-gpu") == 0) {
        exitCode = Stack::Validation::ValidateHdrGpuFusion() ? 0 : 66;
        return true;
    }

    if (argc > 1 &&
        std::strcmp(argv[1], "--validate-shared-burst-gpu") == 0) {
        exitCode = Stack::Validation::ValidateSharedBurstGpuFusion() ? 0 : 67;
        return true;
    }

    if (argc > 1 &&
        std::strcmp(argv[1], "--validate-raw-rgb-denoise-gpu") == 0) {
        exitCode = Stack::Validation::ValidateRawRgbDenoiseGpuShaders() ? 0 : 68;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-multiframe-contracts") == 0) {
        exitCode = Stack::Validation::ValidateUnifiedMultiFrameContracts() ? 0 : 51;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-multiframe-phase0") == 0) {
        exitCode = Stack::Validation::ValidateUnifiedMultiFramePhase0() ? 0 : 52;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-multiframe-estimator") == 0) {
        exitCode = Stack::Validation::ValidateUnifiedMultiFrameEstimator() ? 0 : 53;
        return true;
    }

    if (argc > 1 &&
        std::strcmp(argv[1], "--validate-multiframe-prepared-tiles") == 0) {
        exitCode =
            Stack::Validation::ValidateUnifiedMultiFramePreparedTiles() ? 0 : 54;
        return true;
    }

    if (argc > 1 && std::strcmp(
            argv[1], "--validate-shared-burst-v1") == 0) {
        exitCode = Stack::Validation::ValidateSharedBurstV1() ? 0 : 55;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--run-mfd-corpus-entry") == 0) {
        if (argc < 7 || std::strcmp(argv[3], "--sample") != 0 ||
            std::strcmp(argv[5], "--output") != 0) {
            std::cerr
                << "Usage: Stack.exe --run-mfd-corpus-entry <absolute-definition-json> --sample <sample-id> --output <absolute-directory> [--memory-mib <count>] [--workers <count>] [--backend shared-burst|legacy-ra-cfa] [--alignment full|translation-only|identity]"
                << std::endl;
            exitCode = 44;
            return true;
        }
        std::uint64_t memoryMib = 2048u;
        std::uint32_t workers = 1u;
        std::string backendId = "legacy-ra-cfa";
        std::string alignmentModeId = "full";
        try {
            for (int index = 7; index < argc; index += 2) {
                if (index + 1 >= argc) throw std::invalid_argument("missing value");
                if (std::strcmp(argv[index], "--memory-mib") == 0) {
                    memoryMib = std::stoull(argv[index + 1]);
                } else if (std::strcmp(argv[index], "--workers") == 0) {
                    const std::uint64_t parsed = std::stoull(argv[index + 1]);
                    if (parsed > std::numeric_limits<std::uint32_t>::max()) {
                        throw std::out_of_range("worker count");
                    }
                    workers = static_cast<std::uint32_t>(parsed);
                } else if (std::strcmp(argv[index], "--backend") == 0) {
                    backendId = argv[index + 1];
                } else if (std::strcmp(argv[index], "--alignment") == 0) {
                    alignmentModeId = argv[index + 1];
                } else {
                    throw std::invalid_argument("unknown option");
                }
            }
            if (memoryMib == 0u || workers == 0u ||
                memoryMib > std::numeric_limits<std::uint64_t>::max() /
                    (1024u * 1024u)) {
                throw std::out_of_range("resource limit");
            }
        } catch (const std::exception&) {
            std::cerr << "MFD corpus runner resource options are invalid."
                      << std::endl;
            exitCode = 44;
            return true;
        }
        std::string error;
        if (!Stack::Validation::RunMfdCorpusEntry(
                argv[2],
                argv[4],
                argv[6],
                memoryMib * 1024u * 1024u,
                workers,
                backendId,
                alignmentModeId,
                &error)) {
            std::cerr << "MFD corpus processing failed: " << error << std::endl;
            exitCode = 44;
            return true;
        }
        std::cout << "Experimental MFD corpus result written atomically to "
                  << argv[6] << std::endl;
        exitCode = 0;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-node-math-phase4") == 0) {
        exitCode = Stack::Validation::ValidateNodeMathPhase4Integration() ? 0 : 24;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-node-math-phase5") == 0) {
        exitCode = Stack::Validation::ValidateNodeMathPhase5Integration() ? 0 : 25;
        return true;
    }
    if (argc > 2 && std::strcmp(argv[1], "--validate-graph-modularity") == 0) {
        exitCode = Stack::Validation::ValidateGraphModularity(argv[2]) ? 0 : 25;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-viewport-calibration") == 0) {
        exitCode = Stack::Validation::ValidateNodeMathPhase6Integration(true) ? 0 : 27;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-node-math-phase6") == 0) {
        const bool transactionsOnly = argc == 3 && std::strcmp(argv[2], "--transactions-only") == 0;
        const bool framingOnly = argc == 3 && std::strcmp(argv[2], "--framing-only") == 0;
        if (argc != 2 && !transactionsOnly && !framingOnly) { std::cerr << "Usage: Stack.exe --validate-node-math-phase6 [--transactions-only | --framing-only]\n"; exitCode = 27; return true; }
        exitCode = Stack::Validation::ValidateNodeMathPhase6Integration(false, transactionsOnly, framingOnly) ? 0 : 27;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--write-node-socket-catalog") == 0) {
        if (argc != 3) {
            std::cerr << "Usage: Stack.exe --write-node-socket-catalog <absolute-output-path>" << std::endl;
            exitCode = 26;
            return true;
        }
        std::string error;
        if (!Stack::Validation::WriteNodeSocketCatalog(argv[2], &error)) {
            std::cerr << "Socket catalog generation failed: " << error << std::endl;
            exitCode = 26;
            return true;
        }
        std::cout << "Socket catalog written to " << argv[2] << std::endl;
        exitCode = 0;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-tone-curve-auto") == 0) {
        exitCode = Stack::Validation::ValidateToneCurveAutoIntegration() ? 0 : 4;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-develop-auto-solve") == 0) {
        exitCode = Stack::Validation::ValidateDevelopAutoSolveBehavior() ? 0 : 7;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-develop-node-smoke") == 0) {
        exitCode = Stack::Validation::ValidateDevelopNodeSmoke() ? 0 : 5;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-develop-real-raw-smoke") == 0) {
        exitCode = Stack::Validation::ValidateDevelopRealRawSmoke(argc - 2, argv + 2) ? 0 : 6;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-ffmpeg-provider") == 0) {
        exitCode = Stack::Validation::ValidateFFmpegProvider() ? 0 : 16;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-workspace-loading-smoke") == 0) {
        exitCode = Stack::Validation::ValidateRawWorkspaceLoadingSmoke(argc - 2, argv + 2) ? 0 : 8;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-starting-point-records") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointRecords(argc - 2, argv + 2) ? 0 : 9;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-starting-point-editor-state") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointEditorStateHandoff() ? 0 : 17;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--check-raw-starting-point-annotations") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointAnnotationCheck(argc - 2, argv + 2) ? 0 : 11;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--check-raw-starting-point-stage-evidence") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointStageEvidenceCheck(argc - 2, argv + 2) ? 0 : 12;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--summarize-raw-starting-point-records") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointRecordSummary(argc - 2, argv + 2) ? 0 : 10;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--check-raw-starting-point-constant-review") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointConstantReviewCheck(argc - 2, argv + 2) ? 0 : 13;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--check-raw-starting-point-validation-gates") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointValidationGates(argc - 2, argv + 2) ? 0 : 15;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--raw-starting-point-validation-workflow") == 0) {
        exitCode = Stack::Validation::ValidateRawStartingPointValidationWorkflow(argc - 2, argv + 2) ? 0 : 14;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-evidence-foundation") == 0) {
        exitCode = Stack::Validation::ValidateRawEvidenceFoundation(argc - 2, argv + 2) ? 0 : 18;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-rendered-feature-foundation") == 0) {
        exitCode = Stack::Validation::ValidateRenderedFeatureFoundation(argc - 2, argv + 2) ? 0 : 19;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-candidate-surfaces") == 0) {
        exitCode = Stack::Validation::ValidatePreciseCandidateSurfaces(argc - 2, argv + 2) ? 0 : 20;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-optimizer-benchmarks") == 0) {
        exitCode = Stack::Validation::ValidateRawOptimizerBenchmarks(argc - 2, argv + 2) ? 0 : 21;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-precise-dry-run") == 0) {
        exitCode = Stack::Validation::ValidatePreciseDryRun(argc - 2, argv + 2) ? 0 : 22;
        return true;
    }

    if (argc > 1 && std::strcmp(argv[1], "--validate-raw-precise-integration") == 0) {
        exitCode = Stack::Validation::ValidatePreciseIntegration(argc - 2, argv + 2) ? 0 : 23;
        return true;
    }

    return false;
}
