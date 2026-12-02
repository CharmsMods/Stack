# StackBurst is the sole shipping owner of burst reconstruction. The desktop
# links only protocol/data code and starts this executable for processing.
file(GLOB_RECURSE STACK_BURST_PROCESSING_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Bracketing/*.cpp")

set(STACK_BURST_SOURCE_FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Hdr/SdrAppearance.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Hdr/DisplayInfo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Hdr/HdrJpeg.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Hdr/HdrPng.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ThirdParty/stb_image_impl.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/burst/StackBurstMain.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Protocol.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WireData.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Worker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GpuContext.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Selection.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Batch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/SingleImageBatch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/SingleImageDenoise.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/ModelPicker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/ModelCommands.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/AlignmentModelInstall.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawRestormerAdapter.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Denoise/RawRgbDenoiseRecipe.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Denoise/RawDenoiseControlMap.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/OnlineDenoise/OnlineDenoiseModels.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/OnlineDenoise/OnlineModelDownloads.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/OnlineDenoise/OnlineModelArchive.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/OnlineDenoise/Inference.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/LaunchInput.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Window.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowRenderer.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowSession.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowStyle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowView.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/ProjectQueue.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/QueueCapacity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/MergeSelectionReview.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryNavigatorPanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/RawLabGalleryDetails.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryInspector.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryLookEdits.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GallerySavedProjects.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GallerySidebar.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryView.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryViewDrag.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryViewGroups.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryActionRow.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryViewLayout.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GallerySort.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryOrderPreferences.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryViewOptions.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/FolderGalleryCatalog.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/FolderGalleryGrouping.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/GalleryLocationPreferences.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/FolderWorkspace.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/FolderFileActions.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/FolderFileOperations.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Platform/BrowserFileHistory.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawGalleryFilmstripOrganization.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/GalleryDateLabels.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Persistence/BracketDngMaster.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/BrowserPicker.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/ThumbnailCache.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/ThumbnailDng.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowOptions.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowExports.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowProjectRail.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawCameraThumbnail.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemBrowser.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemNavigator.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemBrowserState.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemBrowserPopup.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemBrowserInput.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemBrowserSearch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryFilesystemBrowserPreviews.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/Internal/RawLab/GalleryBrowserMotion.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Search/EverythingSearch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Search/FolderIndex.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Search/FolderIndexStorage.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Search/FolderIndexMonitor.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Search/NameMatch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Async/TaskSystem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Animation/ScalarChannel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Animation/AnimationTypes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/GalleryNavigatorSizing.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Editor/NodeEditors/ControlsPanelScroll.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowEditorPanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/AppHeaderStyle.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/NavigationGlyphs.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/ProjectSidebarMenu.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/AppPaths.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/settings/AppearanceTheme.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Renderer/RenderTilingSettings.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/settings/CreamAppearance.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/settings/CreamPalette.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/App/settings/CreamPalettePersistence.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Library/LibraryControls.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Notifications/NotificationPreferences.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/ReviewPanel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Standalone.cpp"
    ${STACK_BURST_PROCESSING_SOURCES}
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/Contracts.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/Preparation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/NoiseModel.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/SameCfaSampler.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/GlobalRegistration.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/LocalMotion.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/LocalMotionPatch.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/LocalMotionVerification.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/PyramidVariance.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/GpuLocalMotion.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/Reliability.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/MultiFrameDenoise/MemoryPolicy.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawImageData.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawMetadataSerialization.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawCaptureCompatibility.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawProcessingMath.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Demosaic/FloatDemosaic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Demosaic/DirectionalDemosaic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Demosaic/DcbDemosaic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Demosaic/ClassicDemosaic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Demosaic/LmmseDemosaic.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawTechnicalEvidence.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawLoader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/LibRawRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/LibRawDecoder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/FloatMosaicImport.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/DngMetadataSupplement.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/Internal/DngTiffReader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/ReconstructionDepth.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawGallerySimilarity.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawGalleryThumbnailPixels.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawColorTransform.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Raw/RawGpuMemoryBudget.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/NodeMath/ContractTypes.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/NodeMath/Uuid.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Renderer/GLHelpers.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Renderer/GLLoader.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Renderer/GpuMemoryBudget.cpp"
)

if (WIN32)
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/tools/burst/StackBurst.rc.in"
        "${CMAKE_BINARY_DIR}/generated/StackBurst.rc" @ONLY)
    list(APPEND STACK_BURST_SOURCE_FILES "${CMAKE_BINARY_DIR}/generated/StackBurst.rc")
endif()

file(GLOB STACK_BURST_OUTPUT_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Output*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/Look*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/BurstEngine/WindowHdr*.cpp")
add_executable(StackBurst WIN32 ${STACK_BURST_SOURCE_FILES} ${STACK_BURST_OUTPUT_SOURCES})
target_compile_definitions(StackBurst PRIVATE STACK_BURST_PRODUCT=1)
set_target_properties(StackBurst PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${STACK_DEPLOY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${STACK_DEPLOY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${STACK_DEPLOY_DIR}")
target_include_directories(StackBurst PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ThirdParty"
    "${CMAKE_BINARY_DIR}/generated/src"
    "${CMAKE_BINARY_DIR}/generated/src/App")
target_include_directories(StackBurst SYSTEM PRIVATE
    ${CMAKE_BINARY_DIR} ${stack_opencv_BINARY_DIR}
    ${stack_opencv_SOURCE_DIR}/modules/core/include
    ${stack_opencv_SOURCE_DIR}/modules/imgproc/include
    ${stack_opencv_SOURCE_DIR}/modules/features2d/include
    ${stack_opencv_SOURCE_DIR}/modules/flann/include
    ${stack_opencv_SOURCE_DIR}/modules/calib3d/include
    ${stack_opencv_SOURCE_DIR}/modules/stitching/include)
target_link_libraries(StackBurst PRIVATE StackHdrCodec glfw opencv_stitching opencv_calib3d
    opencv_features2d opencv_imgproc opencv_core)
if (STACK_ENABLE_LIBRAW)
    target_compile_definitions(StackBurst PRIVATE STACK_ENABLE_LIBRAW=1)
    target_link_libraries(StackBurst PRIVATE stack_libraw)
    if (WIN32 AND MSVC)
        target_link_options(StackBurst PRIVATE "/DELAYLOAD:libraw.dll")
    endif()
endif()
if (MSVC)
    # SDK C++/WinRT headers used by DisplayInfo support C++17 via their coroutine shim.
    set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/Hdr/DisplayInfo.cpp" APPEND PROPERTY
        COMPILE_DEFINITIONS _SILENCE_EXPERIMENTAL_COROUTINE_DEPRECATION_WARNINGS)
    target_compile_options(StackBurst PRIVATE "/MP${STACK_MSVC_COMPILE_JOBS}" "/utf-8")
    target_link_options(StackBurst PRIVATE "/STACK:2097152" "/ENTRY:wmainCRTStartup")
endif()
if (WIN32)
    target_sources(StackBurst PRIVATE
        "${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp"
        "${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp")
    target_include_directories(StackBurst PRIVATE "${imgui_SOURCE_DIR}/backends")
    target_link_libraries(StackBurst PRIVATE imgui_base d3d11 d3dcompiler dwmapi
        opengl32 shell32 ole32 shlwapi dxgi bcrypt windowscodecs mscms winhttp zlib windowsapp runtimeobject comctl32)
    if (MSVC)
        # Keep standalone-only renderer libraries off the headless startup path.
        target_link_options(StackBurst PRIVATE "/DELAYLOAD:d3d11.dll" "/DELAYLOAD:D3DCOMPILER_47.dll")
        target_link_libraries(StackBurst PRIVATE delayimp)
    endif()
    add_dependencies(StackBurst BakeFonts)
elseif (APPLE)
    target_link_libraries(StackBurst PRIVATE "-framework OpenGL")
else()
    target_link_libraries(StackBurst PRIVATE GL)
endif()
add_dependencies(StackBurst StackRuntimePayload)
