#pragma once
#include "GalleryFilesystemBrowser.h"
#include "Animation/FrameTween.h"
#include "Search/FolderIndex.h"
#include "GalleryBrowserMotion.h"
#ifndef STACK_BURST_PRODUCT
#include "GalleryBrowseWarp.h"
#endif
#include "GalleryBrowserSelection.h"
#include <atomic>
#include <mutex>
#include <set>
#include <string>
#include <vector>
#include <unordered_map>

namespace Stack::Editor::RawLabInternal {
// UI-owned model and worker mailbox. Workers publish immutable listings; only
// the UI thread changes expansion, history, selection or animation state.
struct GalleryFilesystemView::State {
#ifndef STACK_BURST_PRODUCT
    GalleryBrowseWarp browseWarp;
#endif
    enum class Kind { Folder, Desktop, Downloads, Pictures, Drive, Removable, Network, Optical, Image };
    enum class Sort { Name, Created, Modified };
    struct Node {
        std::filesystem::path path;
        std::wstring key, sortKey;
        std::string label, pathLabel, error;
        std::vector<std::shared_ptr<Node>> children;
        std::size_t folderChildren=0;
        Kind kind=Kind::Folder;
        unsigned branch=0;
        std::uint64_t created=0, modified=0;
        Sort childSort=Sort::Name;
        bool childDescending=false;
        bool expanded=false, loaded=false, pending=false, refreshAfterListing=false, matches=true;
        float reveal=0, hover=0, emphasis=0;
        struct InkMotion { Animation::FrameTween disclosure, hover, emphasis; };
        std::unique_ptr<InkMotion> motion;
        unsigned texture=0;
        int previewWidth=0, previewHeight=0, previewFrame=-1;
        bool previewRequested=false;
        std::uint64_t listingGeneration=0, previewGeneration=0;
        bool drive=false,capacityKnown=false,systemDrive=false;
        float gridScroll=0;
        float usedFraction=0;
        std::string capacityLabel;
    };
    struct Result { std::shared_ptr<Node> node; std::vector<std::shared_ptr<Node>> children; std::string error; std::uint64_t generation=0; Sort sort=Sort::Name; bool descending=false; };
    struct Row { std::shared_ptr<Node> node; int depth; bool message=false; };
    std::vector<std::shared_ptr<Node>> roots;
    std::vector<std::shared_ptr<Node>> drives, shortcuts;
    char search[256]{};
    std::wstring searchKey;
    std::vector<std::shared_ptr<Node>> searchResults;
    std::shared_ptr<Search::FolderIndex> searchIndex;
    std::filesystem::path searchCache;
    std::uint64_t searchRequest=0;
    bool focusSearch=false;
    bool searchPending=false,searchScheduled=false,searchLimited=false,searchRefreshing=false;
    std::string searchStatus;
    double searchAt=0;
    std::unordered_map<std::wstring, std::shared_ptr<Node>> listings;
    std::shared_ptr<Node> directory, selection;
    std::function<void(const std::string&)> directoryErrorReporter;
    void ReportDirectoryError(const std::shared_ptr<Node>& node) const;
    struct GridHit {
        std::shared_ptr<Node> node;
        ImRect bounds{};
        std::size_t index = 0;
    };
    GridHit hit;
    std::shared_ptr<Node> rightOrigin;
    std::shared_ptr<Node> contextNode;
    bool contextRequested = false;
    BrowserRightDrag rightDrag;
    std::optional<BrowserSelectionRange> selectedRange;
    bool escapeConsumed = false;
    std::vector<std::filesystem::path> draggedImages;
    std::shared_ptr<Node> leftOrigin;
    std::size_t leftIndex = 0;
    std::filesystem::path dropFolder;
    bool movingImages = false;
    std::optional<BrowserFiles::Result> confirmFile;
    std::optional<BrowserFiles::Request> renameFile;
    bool nameRequested = false;
    char fileName[1024]{};
    bool foldersOnly = false, capturePicker = false, treeAnimating = false;
    unsigned pendingListings = 0;
    std::set<std::size_t> pickedIndices;
    std::optional<std::size_t> pickAnchor;
    void Pick(std::size_t index, bool add, bool range);
    bool GridSelected(std::size_t index) const;
    void CancelGridInput(bool clearSelection);
    bool resetGridScroll = false;
    std::string addressError;
    std::vector<Row> rows;
    std::mutex mutex;
    std::vector<Result> results;
    std::function<void()> listingWake; // Protected by mutex.
    void Publish(Result result);
    struct Preview { std::shared_ptr<Node> node; std::vector<unsigned char> pixels; int width=0,height=0; std::uint64_t generation=0; };
    std::uint64_t previewGeneration=0;
    std::vector<Preview> previews;
    std::atomic<bool> previewReady{false};
    std::vector<std::shared_ptr<Node>> previewNodes;
    int previewPending=0;
    bool publishNavigation=false, closeRequested=false, refreshRequested=false;
    std::optional<std::filesystem::path> openImage;
    float tileSize=156.f;
    Sort sort=Sort::Name;
    bool descending=false, listView=false, compactLocations=false;
    float compactOpacity=1.f;
    Animation::FrameTween compactTransition;
    void ShowCompactLocations(bool show) {
        if(compactLocations==show)return;
        compactLocations=show;compactOpacity=.35f;compactTransition.Reset(compactOpacity);
        motion.Stop();
    }
    struct ScrollMotion {
        float value=0, target=0;
        Animation::FrameTween tween;
        bool active=false;
    } treeScroll, gridScroll;
    void ApplyOrder(Sort next, bool newestFirst);
    static void Order(std::vector<std::shared_ptr<Node>>& items, Sort sort, bool descending);
    GalleryBrowserMotion motion;
    ImRect gridBounds{},navigationTile{};
    std::wstring returnFolder;
    bool locateReturn=false;
    std::wstring publishedKey;
    std::atomic<bool> ready{false};
    std::atomic<bool> closed{false};
    bool dirty=true, started=false, rootsPending=false;
    bool revealRequested=false, scrollToCurrent=false, colors=true, showFilter=false;
    std::string locationsError;
    char address[2048]{}, filter[256]{};
    std::wstring currentKey, filterKey;
    std::filesystem::path current;
    std::vector<std::filesystem::path> ancestors, history;
    std::vector<std::string> ancestorLabels;
    std::size_t historyIndex=0;
    std::optional<std::size_t> requestedHistory;
    std::shared_ptr<Node> scrollAnchor;
    float anchorOffset=0;
    int visibleFirst=0, visibleLast=-1;
    bool anchorMessage=false, revealRow=false;
    std::optional<float> restoreRow;
    static std::wstring Key(const std::filesystem::path& path);
    static std::shared_ptr<Node> Make(const std::filesystem::path& path,const std::string& name={},Kind kind=Kind::Folder);
    void Merge(std::vector<std::shared_ptr<Node>>& existing,std::vector<std::shared_ptr<Node>> incoming);
    void Request(const std::shared_ptr<State>& self,const std::shared_ptr<Node>& node);
    void Start(const std::shared_ptr<State>& self);
    void Reveal(const std::shared_ptr<State>& self);
    void Pump(const std::shared_ptr<State>& self,bool showTree);
    void Navigate(const std::filesystem::path& path);
    void FilterChanged();
    void Collapse();
    void RequestPreview(const std::shared_ptr<State>& self,const std::shared_ptr<Node>& node);
    void PumpPreviews();
    void ReleasePreviews();
    void InvalidatePreviews(const std::function<bool(const std::filesystem::path&)>& affected);
    void SearchChanged();
    void PumpSearch(const std::shared_ptr<State>& self);
};
}
