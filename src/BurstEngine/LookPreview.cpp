#include "LookPreview.h"
#include "LookPreset.h"
#include "Hdr/Color.h"
#include <algorithm>
#include <cmath>

namespace Stack::BurstEngine {
LookPreview::LookPreview():worker_([this]{ Run(); }) {}
LookPreview::~LookPreview() {
    {std::lock_guard lock(mutex_); stop_=true; cancelOp_=true; ++revision_; ++sourceGeneration_; request_.reset();}
    cv_.notify_one();
    worker_.join();
    if(operationThread_.joinable()) operationThread_.join();
}
void LookPreview::SetWake(std::function<void()> wake) {
    std::lock_guard lock(mutex_);
    wake_=std::move(wake);
}
void LookPreview::Push(Work task) {
    {std::lock_guard lock(mutex_); tasks_.push_back(std::move(task));}
    cv_.notify_one();
}
void LookPreview::Publish(LookEvent event) {
    std::function<void()> notify;
    {
        std::lock_guard lock(mutex_);
        if (stop_) return;
        if(event.action==LookEvent::Action::Progress && !events_.empty() &&
           events_.back().action==event.action && events_.back().path==event.path)
            events_.back()=std::move(event);
        else events_.push_back(std::move(event));
        ready_=true;
        notify=wake_;
    }
    if(notify) notify();
}
std::deque<LookEvent> LookPreview::Receive() {
    if(!ready_) return {};
    std::lock_guard lock(mutex_);
    ready_=false;
    std::deque<LookEvent> out;
    out.swap(events_);
    for(const auto& e:out) {
        if(e.action==LookEvent::Action::Save || e.action==LookEvent::Action::SavedPreset ||
           e.action==LookEvent::Action::Preset) {
            --writes_;
            auto pending=pendingWrites_.find(e.path);
            if(pending!=pendingWrites_.end() && !--pending->second) pendingWrites_.erase(pending);
        }
        if(e.action==LookEvent::Action::Export || e.action==LookEvent::Action::Collect) {operation_=false;operationPath_.clear();}
    }
    return out;
}
void LookPreview::Load(std::filesystem::path path,std::uint64_t requestId) {
    Push([this,path=std::move(path),requestId]{
        LookEvent event{LookEvent::Action::Loaded,path,requestId};
        try {
            // Opening a project from the picker must see our most recent edits.
            std::optional<LookProject> pending;
            {
                std::lock_guard lock(mutex_);
                auto it=saves_.find(path);
                if(it!=saves_.end()) {pending.emplace(std::move(it->second)); saves_.erase(it);}
            }
            if(pending) Persist(*pending);
            event.document=std::make_shared<LookProject>(OpenLookProject(path));
        }
        catch(const std::exception& e) {event.failed=true; event.message=e.what();}
        Publish(std::move(event));
    });
}
void LookPreview::Save(const LookProject& doc) {
    {
        std::lock_guard lock(mutex_);
        if(saves_.insert_or_assign(doc.manifest,doc).second) {++writes_;++pendingWrites_[doc.manifest];}
        nextSave_=std::chrono::steady_clock::now()+std::chrono::milliseconds(220);
    }
    cv_.notify_one();
}
void LookPreview::Persist(const LookProject& project) {
    LookEvent event{LookEvent::Action::Save,project.manifest};
    try { SaveLookProject(project); }
    catch(const std::exception& e) {event.failed=true; event.message=e.what();}
    Publish(std::move(event));
}
std::uint64_t LookPreview::Render(const LookProject& doc,LookTarget target,bool hardware,bool interactive) {
    std::lock_guard lock(mutex_);
    if(requestedSource_!=doc.manifest) {requestedSource_=doc.manifest; ++sourceGeneration_;}
    const auto rev=++revision_;
    request_=PreviewJob{doc,target,hardware,interactive,rev,sourceGeneration_.load()};
    cv_.notify_one();
    return rev;
}
void LookPreview::ClearPreview() {
    std::lock_guard lock(mutex_);
    ++revision_;
    ++sourceGeneration_;
    requestedSource_.clear();
    request_.reset();
    cv_.notify_one();
}
void LookPreview::Run() {
    const auto apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    for(;;) {
        Work task;
        std::optional<PreviewJob> preview;
        std::optional<LookProject> save;
        {
            std::unique_lock lock(mutex_);
            while(!stop_ && tasks_.empty() && !request_ && saves_.empty() &&
                  !(requestedSource_.empty() && scene_)) cv_.wait(lock);
            if(requestedSource_.empty() && scene_) {scene_.reset(); preparedSource_.clear();}
            if(!saves_.empty() && (stop_ || nextSave_<=std::chrono::steady_clock::now())) {
                auto it=saves_.begin();
                save.emplace(std::move(it->second));
                saves_.erase(it);
            } else if(!tasks_.empty()) {task=std::move(tasks_.front()); tasks_.pop_front();}
            else if(stop_) break;
            else if(request_) {preview=std::move(request_); request_.reset();}
            else if(!saves_.empty()) {cv_.wait_until(lock,nextSave_); continue;}
        }
        if(save) Persist(*save);
        else if(task) task();
        else if(preview) BuildPreview(*preview);
    }
    if(SUCCEEDED(apartment)) CoUninitialize();
}
void LookPreview::BuildPreview(const PreviewJob& j) {
    LookEvent event{LookEvent::Action::Preview,j.document.manifest,0,j.revision};
    try {
        if(!scene_ || preparedSource_!=j.document.manifest) {
            scene_.reset();
            auto req=DefaultLookOperation();
            req.shouldCancel=[&]{return stop_ || sourceGeneration_!=j.sourceGeneration;};
            auto scene=LoadLookPreview(j.document,req);
            if(req.shouldCancel()) return;
            scene_=std::make_unique<LookScene>(std::move(scene));
            preparedSource_=j.document.manifest;
        }
        if(revision_!=j.revision) return;
        auto frame=std::make_shared<LookFrame>();
        const unsigned stride=j.interactive?std::max(1u,(std::max(scene_->width,scene_->height)+383)/384):1;
        frame->width=(scene_->width+stride-1)/stride; frame->height=(scene_->height+stride-1)/stride;
        frame->look=j.document.active;frame->interactive=j.interactive;
        frame->sceneDefaults=SceneDefaultLook(j.document.active,*scene_);
        frame->target=j.target; frame->hardwareHdr=j.hardware && j.target==LookTarget::Hdr;
        const size_t count=size_t(frame->width)*frame->height;
        frame->samples.resize(count);
        if(frame->hardwareHdr) frame->hdr.resize(count); else frame->sdr.resize(count);
        const float low=std::clamp(scene_->darkEv-.5f,LookMinEv,LookMaxEv-4.f);
        const float high=std::clamp(scene_->brightEv+.5f,low+4.f,LookMaxEv);
        const float span=LookMaxEv-LookMinEv;
        frame->neutralToneAnchors=NeutralToneIntent((low-LookMinEv)/span,(high-LookMinEv)/span);
        LookRenderer renderer(*scene_,j.document.looks[static_cast<unsigned>(j.document.active)],j.target);
        for(unsigned y=0;y<frame->height;++y) {
            if(stop_ || sourceGeneration_!=j.sourceGeneration || (!j.interactive && revision_!=j.revision)) return;
            for(unsigned x=0;x<frame->width;++x) {
                const auto sample=renderer.Pixel(std::min(scene_->width-1,x*stride+stride/2),
                                                 std::min(scene_->height-1,y*stride+stride/2));
                const auto index=size_t(y)*frame->width+x;
                frame->samples[index]={sample.sceneX,sample.renderedY};
                if(frame->hardwareHdr) {
                    frame->hdr[index]={sample.rgb[0],sample.rgb[1],sample.rgb[2],1};
                } else {
                    // SDR simulation fits the entire HDR mastering range and preserves channel ratios.
                    const float scale=j.target==LookTarget::Hdr?1.f/Hdr::MasterHeadroom:1.f;
                    std::uint32_t pixel=0xff000000u;
                    for(unsigned c=0;c<3;++c) {
                        const auto code=std::lround(std::clamp(Hdr::Srgb(sample.rgb[c]*scale),0.f,1.f)*255);
                        pixel|=std::uint32_t(code)<<(8*c);
                    }
                    frame->sdr[index]=pixel;
                }
            }
        }
        event.frame=std::move(frame);
    } catch(const std::exception& e) {event.failed=true; event.message=e.what();}
    if(revision_==j.revision || (j.interactive && !event.failed && sourceGeneration_==j.sourceGeneration))
        Publish(std::move(event));
}
void LookPreview::Operate(LookEvent event,std::function<void(LookEvent&)> action) {
    if(operation_.exchange(true)) return;
    operationPath_=event.path;
    cancelOp_=false;
    if(operationThread_.joinable()) operationThread_.join();
    operationThread_=std::thread([this,event=std::move(event),action=std::move(action)]() mutable {
        const auto apartment=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        try {action(event);}
        catch(const std::exception& e) {event.failed=true; event.message=e.what();}
        if(SUCCEEDED(apartment)) CoUninitialize();
        Publish(std::move(event));
    });
}
void LookPreview::Export(LookProject doc,std::filesystem::path folder,std::vector<Output::Format> formats,
                         bool both,std::uint64_t id) {
    LookEvent event{LookEvent::Action::Export,doc.manifest,id};
    Operate(std::move(event),[this,doc=std::move(doc),folder=std::move(folder),formats=std::move(formats),both]
        (LookEvent& completed) {
            auto request=DefaultLookOperation();
            request.shouldCancel=[this]{return cancelOp_.load() || stop_.load();};
            auto last=std::chrono::steady_clock::time_point{};
            request.reportProgress=[&](double fraction,const std::string& message){
                const auto now=std::chrono::steady_clock::now();
                if(now-last<std::chrono::milliseconds(150)) return;
                last=now;
                LookEvent status{LookEvent::Action::Progress,doc.manifest};
                status.message=message+" ("+std::to_string(int(std::clamp(fraction,0.,1.)*100))+"%)";
                Publish(std::move(status));
            };
            try {
                completed.outputs=ExportLookProject(doc,folder,formats,both,request);
            } catch(...) {
                // Every completed file is recorded before the writer starts the next.
                // Recover these paths even when the remaining formats were canceled.
                try {completed.outputs=OpenLookProject(doc.manifest).outputs;} catch(const std::exception&) {}
                throw;
            }
            completed.message="Exported "+std::to_string(completed.outputs.size())+" files";
        });
}
void LookPreview::Collect(LookProject doc,std::uint64_t id) {
    LookEvent event{LookEvent::Action::Collect,doc.manifest,id};
    Operate(std::move(event),[this,doc=std::move(doc)](LookEvent& completed) mutable {
        CollectLookOriginals(doc,[this]{return cancelOp_.load() || stop_.load();});
        completed.document=std::make_shared<LookProject>(std::move(doc));
        completed.message="Originals collected";
    });
}
void LookPreview::SavePreset(std::filesystem::path path,const LookProject& doc,bool adaptive) {
    const auto settings=doc.looks[static_cast<unsigned>(doc.active)];
    ++writes_;++pendingWrites_[doc.manifest];
    Push([this,path=std::move(path),settings,adaptive,manifest=doc.manifest]{
        LookEvent event{LookEvent::Action::SavedPreset,manifest};
        try {SaveLookPreset(path,settings,adaptive); event.message="Look preset saved";}
        catch(const std::exception& e) {event.failed=true; event.message=e.what();}
        Publish(std::move(event));
    });
}
void LookPreview::LoadPreset(std::filesystem::path path,const LookProject& doc,LookSettings defaults,std::uint64_t rev) {
    ++writes_;++pendingWrites_[doc.manifest];
    Push([this,path=std::move(path),doc,defaults,rev]{
        LookEvent event{LookEvent::Action::Preset,doc.manifest,0,rev};
        try {
            event.document=std::make_shared<LookProject>(doc);
            auto settings=LoadLookPreset(path,defaults);
            settings.kind=doc.active;
            event.document->looks[static_cast<unsigned>(doc.active)]=std::move(settings);
            event.message="Look preset applied";
        } catch(const std::exception& e) {event.failed=true; event.message=e.what();}
        Publish(std::move(event));
    });
}
}
