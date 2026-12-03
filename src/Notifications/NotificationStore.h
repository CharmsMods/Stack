#pragma once

#include "NotificationModel.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace Stack::Notifications {

class Notifier;

struct RunningActivityIdentity {
    OwnerId ownerId = 0;
    OperationId operationId = 0;
    std::string title;
};

struct PreviewIdentity {
    EventId eventId = 0;
    std::uint64_t revision = 0;
};

// Application-owned, session-only records. Posting and activity updates are
// thread safe. Action handlers and their feature guards run on the main thread.
class NotificationStore : public std::enable_shared_from_this<NotificationStore> {
public:
    NotificationStore();
    // Receives accepted failures while serialized with their record update. Sink
    // implementations may enqueue bounded data only, never perform filesystem I/O.
    using ErrorSink = std::function<void(const std::string&, const NoticeSpec&, const std::string&)>;
    void SetErrorSink(ErrorSink sink);

    Notifier ForOwner(OwnerId id, std::string label,
        OwnerKind kind = OwnerKind::Project);
    void InvalidateOwner(OwnerId id);
    void SetOwnerLabel(OwnerId id, std::string label);
    bool IsOwnerValid(const Owner& owner) const;
    bool IsOperationCurrent(const Owner& owner, OperationId operation) const;
    std::vector<Record> Snapshot() const;
    // Collector deduplication only needs identity, not callback/preview payloads.
    // Excludes collected-activity records, but preserves dismissed and invalid
    // owners' records while Running, matching the collector's existing rule.
    std::vector<RunningActivityIdentity> SnapshotOwnedRunningActivities() const;
    // Retain an eligible current dialog; otherwise use the first requested
    // nonterminal record in store order. Neither query copies feature payloads.
    EventId FindRequestedDialog(EventId current = 0) const;
    // Preview eligibility deliberately does not require a valid owner or a
    // nonterminal state; only unseen, enabled, undismissed, non-Running records.
    std::optional<PreviewIdentity> FindLatestPreview(std::uint64_t afterRevision) const;
    // Aggregate queries must not copy callback captures or preview leases just
    // to draw the per-frame indicator. Uses the same rule as Record rendering.
    std::size_t CountNeedsAttention() const;
    std::optional<Record> Find(EventId id) const;
    bool CanInvokeAction(EventId event, std::size_t action) const;
    ActionResult InvokeAction(EventId event, std::size_t action);
    void FinishAction(EventId event, std::size_t action, ActionResult result);
    void Resolve(EventId event);
    void Dismiss(EventId event);
    void Show(EventId event);
    void RequestCenter(EventId event);
    void CloseDialog(EventId event);
    void ClearCompleted();

private:
    friend class Notifier;
    EventId Post(const Owner& owner, NoticeSpec spec, RecordKind kind);
    ActivityHandle BeginActivity(const Owner& owner, NoticeSpec spec);
    OperationId NewOperation(const Owner& owner);
    void InvalidateOperation(const Owner& owner, OperationId operation);
    void UpdateActivity(const Owner& owner, ActivityHandle activity,
        std::string stage, std::optional<Progress> progress, std::string details);
    void EndActivity(const Owner& owner, ActivityHandle activity,
        Outcome outcome, std::string message, std::string details, bool preview);
    void ForgetActivity(const Owner& owner, ActivityHandle activity);
    bool IsOwnerValidLocked(const Owner& owner) const;
    void TrimLocked();
    void ReleaseCaptures();
    void RetireCallbacksLocked(NoticeSpec& content);
    void ApplyActionResultLocked(Record& record, std::size_t action, ActionResult result);

    struct CaptureRelease {
        NotificationStore& store;
        ~CaptureRelease() { store.ReleaseCaptures(); }
    };

    struct OwnerState { Owner value; bool valid = true; };
    ErrorSink m_ErrorSink;
    mutable std::mutex m_Mutex;
    std::unordered_map<OwnerId, OwnerState> m_Owners;
    std::unordered_map<OperationId, Owner> m_Operations;
    std::unordered_set<OperationId> m_InvalidOperations;
    std::vector<Record> m_Records;
    std::vector<NoticeSpec> m_ReleasedContent;
    std::thread::id m_MainThread;
    EventId m_NextEvent = 1;
    OperationId m_NextOperation = 1;
    std::uint64_t m_Revision = 0;
};

} // namespace Stack::Notifications
