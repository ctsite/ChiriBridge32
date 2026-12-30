// SPDX-License-Identifier: GPL-3.0-or-later
//
// The robot vacuum's endpoint: RVC Run Mode, RVC Clean Mode, RVC
// Operational State, Service Area for its rooms, and Power Source.
//
// Two tasks meet here. Commands of controllers arrive on Matter's own task,
// with its stack lock held. The robot's news are picked up by a task of this
// file, which takes that lock before it touches anything they share.

#include "mt_priv.h"

#include <stdio.h>
#include <string.h>

#include <new>

#include <app/clusters/mode-base-server/CodegenIntegration.h>
#include <app/clusters/operational-state-server/CodegenIntegration.h>
#include <app/clusters/power-source-server/power-source-server.h>
#include <app/clusters/service-area-server/service-area-delegate.h>
#include <app/clusters/service-area-server/service-area-server.h>
#include <app/clusters/service-area-server/service-area-storage-delegate.h>
#include <esp_matter_delegate_callbacks.h>
#include <lib/support/Span.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mt_map.h"

using namespace esp_matter;
using namespace chip::app::Clusters;
using chip::CharSpan;
using chip::MutableCharSpan;
using chip::to_underlying;
using chip::app::DataModel::Nullable;
using chip::Protocols::InteractionModel::Status;

static const char *TAG = "matter";

// How long the bridge shows what a controller asked for while the robot
// hasn't confirmed it, as in HomeKit. It is asked again about two seconds
// after a command, but can take several more to act.
#define HOLD_MS 20000
// A start refused because of the robot's error is let through when it is
// asked for again within this time: whoever saw to it knows better than a
// state read half a minute ago.
#define INSIST_MS 60000

// mt_map.h has these numbers without the SDK.
using OpState = OperationalState::OperationalStateEnum;
using RvcState = RvcOperationalState::OperationalStateEnum;
using RvcError = RvcOperationalState::ErrorStateEnum;
static_assert(MT_STOPPED == to_underlying(OpState::kStopped) && MT_RUNNING == to_underlying(OpState::kRunning) &&
              MT_PAUSED == to_underlying(OpState::kPaused) && MT_ERROR == to_underlying(OpState::kError));
static_assert(MT_SEEKING == to_underlying(RvcState::kSeekingCharger) &&
              MT_CHARGING == to_underlying(RvcState::kCharging) && MT_DOCKED == to_underlying(RvcState::kDocked) &&
              MT_EMPTYING == to_underlying(RvcState::kEmptyingDustBin) &&
              MT_WASHING == to_underlying(RvcState::kCleaningMop));

namespace {

char s_id[CHB_ID_LEN];
uint16_t s_ep;
TaskHandle_t s_task;

// What the worker is woken for.
enum : uint32_t {
    EV_STATE = 1 << 0,
    EV_INFO = 1 << 1,
    EV_ROOMS = 1 << 2,
    EV_REFUSED = 1 << 3,
    EV_HOLD = 1 << 4, // a command came: see again when its time is up
};

// Everything below needs the stack lock.
//
// The robot rests on its dock most of the time, so that is what the bridge
// says before it has heard from it.
mt_view_t s_real = {.cleaning = false, .op = MT_DOCKED, .error = 0}; // the robot's own
mt_view_t s_shown = s_real;                                          // what controllers see

// The state a command leads to, shown at once and until the robot confirms
// it, refuses, or its time is up. Without this, a state read just before the
// command would undo it on the controller's screen for a moment.
struct {
    bool on;
    mt_view_t want;
    TickType_t until;
} s_hold;
struct {
    bool on;
    uint8_t want;
    TickType_t until;
} s_mode_hold;

bool passed(TickType_t t)
{
    return static_cast<int32_t>(xTaskGetTickCount() - t) >= 0;
}

void wake(uint32_t why)
{
    if (s_task) {
        xTaskNotify(s_task, why, eSetBits);
    }
}

CharSpan text(const char *s)
{
    return CharSpan::fromCharString(s);
}

constexpr char kNoAnswer[] = "The robot doesn't answer";

// ---- Modes ------------------------------------------------------------------------

using ModeTag = chip::app::Clusters::detail::Structs::ModeTagStruct::Type;
using ModeResponse = ModeBase::Commands::ChangeToModeResponse::Type;

void answer(ModeResponse &r, uint8_t status, const char *why)
{
    r.status = status;
    r.statusText.SetValue(text(why)); // sent after the callback: `why` must last
}

CHIP_ERROR copy_tags(const uint16_t *tags, size_t n, chip::app::DataModel::List<ModeTag> &out)
{
    VerifyOrReturnError(out.size() >= n, CHIP_ERROR_INVALID_ARGUMENT);
    for (size_t i = 0; i < n; i++) {
        out[i] = ModeTag();
        out[i].value = tags[i];
    }
    out.reduce_size(n);
    return CHIP_NO_ERROR;
}

enum : uint8_t { RUN_IDLE, RUN_CLEANING, RUN_MODES };

class RunMode : public ModeBase::Delegate {
public:
    CHIP_ERROR Init() override { return CHIP_NO_ERROR; }
    CHIP_ERROR GetModeLabelByIndex(uint8_t i, MutableCharSpan &label) override
    {
        VerifyOrReturnError(i < RUN_MODES, CHIP_ERROR_PROVIDER_LIST_EXHAUSTED);
        return chip::CopyCharSpanToMutableCharSpan(text(i == RUN_IDLE ? "Idle" : "Cleaning"), label);
    }
    CHIP_ERROR GetModeValueByIndex(uint8_t i, uint8_t &value) override
    {
        VerifyOrReturnError(i < RUN_MODES, CHIP_ERROR_PROVIDER_LIST_EXHAUSTED);
        value = i;
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetModeTagsByIndex(uint8_t i, chip::app::DataModel::List<ModeTag> &tags) override
    {
        VerifyOrReturnError(i < RUN_MODES, CHIP_ERROR_PROVIDER_LIST_EXHAUSTED);
        const uint16_t tag = to_underlying(i == RUN_IDLE ? RvcRunMode::ModeTag::kIdle : RvcRunMode::ModeTag::kCleaning);
        return copy_tags(&tag, 1, tags);
    }
    void HandleChangeToMode(uint8_t mode, ModeResponse &r) override;

    bool Set(uint8_t mode) { return GetInstance() && GetInstance()->UpdateCurrentMode(mode) == Status::Success; }
    uint8_t Get() { return GetInstance() ? GetInstance()->GetCurrentMode() : static_cast<uint8_t>(RUN_IDLE); }

private:
    TickType_t mRefused = 0; // when a start was last refused for an error, 0: not lately
};

// Controllers keep these numbers: a mode never gets another one.
const struct {
    rr_mode_t mode;
    const char *label;
} CLEAN_MODES[] = {
    {RR_VACUUM, "Vacuum"},
    {RR_MOP, "Mop"},
    {RR_VACUUM_MOP, "Vacuum and mop"},
    {RR_CUSTOM, "Custom for each room"},
    {RR_SMART, "Smart"},
};
constexpr uint8_t N_CLEAN_MODES = sizeof(CLEAN_MODES) / sizeof(CLEAN_MODES[0]);

class CleanMode : public ModeBase::Delegate {
public:
    // The modes this robot has. True when they are others than before.
    bool Read(const rr_model_t &can)
    {
        uint8_t list[N_CLEAN_MODES], n = 0;
        for (uint8_t i = 0; i < N_CLEAN_MODES; i++) {
            if (rr_mode_has(&can, CLEAN_MODES[i].mode)) {
                list[n++] = i;
            }
        }
        const bool mops = can.caps & RR_CAP_MOP;
        const bool same = n == mN && memcmp(list, mList, n) == 0 && mops == mMops;
        memcpy(mList, list, n);
        mN = n;
        mMops = mops;
        return !same;
    }
    bool Has(uint8_t mode) const { return memchr(mList, mode, mN) != nullptr; }
    CHIP_ERROR Init() override { return CHIP_NO_ERROR; }
    CHIP_ERROR GetModeLabelByIndex(uint8_t i, MutableCharSpan &label) override
    {
        VerifyOrReturnError(i < mN, CHIP_ERROR_PROVIDER_LIST_EXHAUSTED);
        return chip::CopyCharSpanToMutableCharSpan(text(CLEAN_MODES[mList[i]].label), label);
    }
    CHIP_ERROR GetModeValueByIndex(uint8_t i, uint8_t &value) override
    {
        VerifyOrReturnError(i < mN, CHIP_ERROR_PROVIDER_LIST_EXHAUSTED);
        value = mList[i];
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetModeTagsByIndex(uint8_t i, chip::app::DataModel::List<ModeTag> &tags) override
    {
        VerifyOrReturnError(i < mN, CHIP_ERROR_PROVIDER_LIST_EXHAUSTED);
        // Every mode says whether it vacuums, mops or does both: that is
        // what controllers name and sort them by.
        const rr_mode_t mode = CLEAN_MODES[mList[i]].mode;
        uint16_t tag[3];
        size_t n = 0;
        if (mode == RR_SMART) {
            tag[n++] = to_underlying(RvcCleanMode::ModeTag::kAuto);
        }
        if (mode != RR_MOP) {
            tag[n++] = to_underlying(RvcCleanMode::ModeTag::kVacuum);
        }
        if (mode == RR_MOP || mode == RR_VACUUM_MOP || (mode != RR_VACUUM && mMops)) {
            tag[n++] = to_underlying(RvcCleanMode::ModeTag::kMop);
        }
        return copy_tags(tag, n, tags);
    }
    void HandleChangeToMode(uint8_t mode, ModeResponse &r) override;

    bool Set(uint8_t mode) { return GetInstance() && GetInstance()->UpdateCurrentMode(mode) == Status::Success; }
    void Changed()
    {
        if (GetInstance()) {
            GetInstance()->ReportSupportedModesChange();
        }
    }

private:
    uint8_t mList[N_CLEAN_MODES] = {};
    uint8_t mN = 0;
    bool mMops = false;
};

// ---- Operational state ---------------------------------------------------------------

using OpError = OperationalState::GenericOperationalError;

// Every state mt_view() can give: the cluster takes no others.
const uint8_t OP_STATES[] = {MT_STOPPED,  MT_RUNNING, MT_PAUSED,   MT_ERROR,  MT_SEEKING,
                             MT_CHARGING, MT_DOCKED,  MT_EMPTYING, MT_WASHING};

class OpStateDelegate : public RvcOperationalState::Delegate {
public:
    Nullable<uint32_t> GetCountdownTime() override { return Nullable<uint32_t>(); } // the robot doesn't say
    CHIP_ERROR GetOperationalStateAtIndex(size_t i, OperationalState::GenericOperationalState &out) override
    {
        VerifyOrReturnError(i < sizeof(OP_STATES), CHIP_ERROR_NOT_FOUND);
        out.Set(OP_STATES[i]); // Matter gives the standard ones no label
        return CHIP_NO_ERROR;
    }
    CHIP_ERROR GetOperationalPhaseAtIndex(size_t, MutableCharSpan &) override { return CHIP_ERROR_NOT_FOUND; }
    void HandlePauseStateCallback(OpError &err) override;
    void HandleResumeStateCallback(OpError &err) override;
    void HandleGoHomeCommandCallback(OpError &err) override;

    OperationalState::Instance *Get() { return GetInstance(); }
};

// ---- Rooms ---------------------------------------------------------------------------

namespace Area = chip::app::Clusters::ServiceArea;

bool idle(void);

// The one map all rooms are on, whatever floor that is: the robot tells only
// the rooms of the floor it is on. Apple Home shows no rooms without a map.
constexpr uint32_t MAP_ID = 1;
constexpr char MAP_NAME[] = "Map";

// A controller chose rooms and the robot hasn't cleaned since.
bool s_chosen_anew;

// The robot's rooms, and those a controller chose. The choice is forgotten
// when the bridge restarts.
class Rooms : public Area::StorageDelegate {
public:
    struct Room {
        uint32_t id;
        char name[sizeof(chb_room_t::name) + 10];
    };
    // Matter wants every room under a name of its own.
    static Room Named(const chb_rooms_t &r, int i)
    {
        const char *own = r.room[i].name;
        const unsigned id = r.room[i].id;
        bool twice = false;
        for (int k = 0; k < i; k++) {
            twice = twice || strcmp(r.room[k].name, own) == 0;
        }
        Room out = {.id = id, .name = ""};
        if (!own[0]) {
            snprintf(out.name, sizeof(out.name), "Room %u", id);
        } else if (twice) {
            snprintf(out.name, sizeof(out.name), "%s (%u)", own, id);
        } else {
            strlcpy(out.name, own, sizeof(out.name));
        }
        return out;
    }
    static void Wrap(const Room &r, Area::AreaStructureWrapper &out)
    {
        using chip::app::DataModel::NullNullable;
        out.SetAreaId(r.id).SetMapId(Nullable<uint32_t>(MAP_ID));
        out.SetLocationInfo(text(r.name), NullNullable, NullNullable);
        out.SetLandmarkInfoNull();
    }
    bool Same(const chb_rooms_t &r) const
    {
        bool same = static_cast<uint32_t>(r.n) == mN;
        for (int i = 0; same && i < r.n; i++) {
            const Room a = Named(r, i);
            same = a.id == mRoom[i].id && strcmp(a.name, mRoom[i].name) == 0;
        }
        return same;
    }
    void Add(const Room &r)
    {
        if (mN < CHB_ROOMS_MAX) {
            mRoom[mN++] = r;
        }
    }
    // The selected rooms by the robot's numbers, or 0 when that is the
    // whole home: none chosen, or all of them.
    int Chosen(uint16_t out[CHB_ROOMS_MAX]) const
    {
        for (uint32_t i = 0; i < mChosen; i++) {
            out[i] = static_cast<uint16_t>(mChoice[i]);
        }
        return mChosen < mN ? static_cast<int>(mChosen) : 0;
    }
    int Every(uint16_t out[CHB_ROOMS_MAX]) const
    {
        for (uint32_t i = 0; i < mN; i++) {
            out[i] = static_cast<uint16_t>(mRoom[i].id);
        }
        return static_cast<int>(mN);
    }

    uint32_t GetNumberOfSupportedAreas() override { return mN; }
    bool GetSupportedAreaByIndex(uint32_t i, Area::AreaStructureWrapper &out) override
    {
        if (i >= mN) {
            return false;
        }
        Wrap(mRoom[i], out);
        return true;
    }
    bool AddSupportedAreaRaw(const Area::AreaStructureWrapper &a, uint32_t &i) override
    {
        i = mN;
        return ModifySupportedAreaRaw(mN, a);
    }
    bool ModifySupportedAreaRaw(uint32_t i, const Area::AreaStructureWrapper &a) override
    {
        if (i > mN || i >= CHB_ROOMS_MAX || a.areaInfo.locationInfo.IsNull()) {
            return false;
        }
        const CharSpan name = a.areaInfo.locationInfo.Value().locationName;
        mRoom[i].id = a.areaID;
        snprintf(mRoom[i].name, sizeof(mRoom[i].name), "%.*s", static_cast<int>(name.size()), name.data());
        mN = i == mN ? mN + 1 : mN;
        return true;
    }
    bool ClearSupportedAreasRaw() override
    {
        const bool any = mN;
        mN = 0;
        return any;
    }

    // Always there, so that no room is ever on a map that isn't.
    uint32_t GetNumberOfSupportedMaps() override { return 1; }
    bool GetSupportedMapByIndex(uint32_t i, Area::MapStructureWrapper &out) override
    {
        if (i > 0) {
            return false;
        }
        out.Set(MAP_ID, text(MAP_NAME));
        return true;
    }
    bool AddSupportedMapRaw(const Area::MapStructureWrapper &, uint32_t &) override { return false; }
    bool ModifySupportedMapRaw(uint32_t, const Area::MapStructureWrapper &) override { return false; }
    bool ClearSupportedMapsRaw() override { return false; }

    uint32_t GetNumberOfSelectedAreas() override { return mChosen; }
    bool GetSelectedAreaByIndex(uint32_t i, uint32_t &out) override
    {
        if (i >= mChosen) {
            return false;
        }
        out = mChoice[i];
        return true;
    }
    bool AddSelectedAreaRaw(uint32_t id, uint32_t &i) override
    {
        if (mChosen >= CHB_ROOMS_MAX) {
            return false;
        }
        i = mChosen;
        mChoice[mChosen++] = id;
        return true;
    }
    bool ClearSelectedAreasRaw() override
    {
        const bool any = mChosen;
        mChosen = 0;
        return any;
    }
    bool RemoveSelectedAreasRaw(uint32_t id) override
    {
        for (uint32_t i = 0; i < mChosen; i++) {
            if (mChoice[i] == id) {
                mChosen--;
                memmove(&mChoice[i], &mChoice[i + 1], (mChosen - i) * sizeof(mChoice[0]));
                return true;
            }
        }
        return false;
    }

    // Progress is an optional attribute the robot has nothing for.
    uint32_t GetNumberOfProgressElements() override { return 0; }
    bool GetProgressElementByIndex(uint32_t, Area::Structs::ProgressStruct::Type &) override { return false; }
    bool AddProgressElementRaw(const Area::Structs::ProgressStruct::Type &, uint32_t &) override { return false; }
    bool ModifyProgressElementRaw(uint32_t, const Area::Structs::ProgressStruct::Type &) override { return false; }
    bool ClearProgressRaw() override { return false; }
    bool RemoveProgressElementRaw(uint32_t) override { return false; }

private:
    Room mRoom[CHB_ROOMS_MAX] = {};
    uint32_t mN = 0;
    uint32_t mChoice[CHB_ROOMS_MAX] = {};
    uint32_t mChosen = 0;
};

class AreaDelegate : public Area::Delegate {
public:
    bool IsSetSelectedAreasAllowed(MutableCharSpan &why) override
    {
        if (idle()) {
            return true;
        }
        (void)chip::CopyCharSpanToMutableCharSpan(text("Rooms can be chosen once the robot has stopped"), why);
        return false;
    }
    bool IsValidSelectAreasSet(const chip::Span<const uint32_t> &, Area::SelectAreasStatus &,
                               MutableCharSpan &) override
    {
        // The cluster checked that the rooms exist, and doesn't ask when they
        // are those chosen already.
        s_chosen_anew = true;
        return true;
    }
    bool IsSupportedAreasChangeAllowed() override { return idle(); }
    bool IsSupportedMapChangeAllowed() override { return false; }
};

RunMode s_run;
CleanMode s_clean;
OpStateDelegate s_op;
Rooms *s_rooms; // 2 KB, only for robots that clean rooms
AreaDelegate s_area_delegate;
Area::Instance *s_areas;
bool s_rooms_changed; // to be shown once the robot is idle
uint32_t s_done_s;    // the last clean controllers were told the end of

bool idle(void)
{
    return s_run.Get() == RUN_IDLE;
}

// ---- What controllers see -----------------------------------------------------------------

void show(const mt_view_t &v)
{
    if (!s_run.Set(v.cleaning ? RUN_CLEANING : RUN_IDLE)) {
        ESP_LOGW(TAG, "Run mode not set");
    }
    OperationalState::Instance *op = s_op.Get();
    if (!op) {
        return;
    }
    if (v.op == MT_ERROR) {
        // Each call is an event for the controllers, so only for a new error.
        if (!(s_shown.op == MT_ERROR && s_shown.error == v.error)) {
            char why[64];
            mt_error_text(v.error, why, sizeof(why));
            op->OnOperationalErrorDetected(
                OpError(mt_error_id(v.error), chip::NullOptional, chip::MakeOptional(text(why))));
        }
    } else if (CHIP_ERROR e = op->SetOperationalState(v.op); e != CHIP_NO_ERROR) {
        ESP_LOGW(TAG, "Operational state 0x%02x not set: %" CHIP_ERROR_FORMAT, v.op, e.Format());
    }
    s_shown = v;
}

// A command was sent that leads to this state.
void expect(bool cleaning, uint8_t op)
{
    s_hold.on = true;
    s_hold.want = {.cleaning = cleaning, .op = op, .error = 0};
    s_hold.until = xTaskGetTickCount() + pdMS_TO_TICKS(HOLD_MS);
    show(s_hold.want);
    wake(EV_HOLD);
}

// ---- Commands -----------------------------------------------------------------------------------

// A job that was paused or that a problem stopped goes on, unless other rooms
// were chosen since; otherwise the rooms chosen, or the whole home.
bool start(const rr_status_t &st)
{
    uint16_t rooms[CHB_ROOMS_MAX];
    int n = s_rooms ? s_rooms->Chosen(rooms) : 0;
    const mt_start_t how = mt_start(&st, n > 0, s_chosen_anew);
    if (how == MT_EVERY_ROOM) {
        n = s_rooms->Every(rooms);
    } else if (how != MT_SOME_ROOMS) {
        n = 0;
    }
    if (n) {
        ESP_LOGI(TAG, "Clean %d rooms", n);
    } else {
        ESP_LOGI(TAG, "%s", how == MT_GO_ON ? "Go on cleaning" : "Clean everything");
    }
    if (!(n ? chb_core_clean_rooms(s_id, rooms, n, 0) : chb_core_do(s_id, CHB_DO_START))) {
        return false;
    }
    expect(true, MT_RUNNING);
    return true;
}

void RunMode::HandleChangeToMode(uint8_t mode, ModeResponse &r)
{
    using Code = RvcRunMode::StatusCode;
    r.status = to_underlying(ModeBase::StatusCode::kSuccess);
    if (mode == RUN_IDLE) {
        // Stops where it is: GoHome is the command that sends it back.
        ESP_LOGI(TAG, "Stop");
        if (!chb_core_do(s_id, CHB_DO_STOP)) {
            answer(r, to_underlying(ModeBase::StatusCode::kGenericFailure), kNoAnswer);
            return;
        }
        expect(false, MT_STOPPED);
        return;
    }
    chb_vac_t v;
    if (!chb_core_vac(s_id, &v) || v.st.phase == RR_OFFLINE) {
        answer(r, to_underlying(ModeBase::StatusCode::kGenericFailure), kNoAnswer);
        return;
    }
    if (v.st.phase == RR_EMPTYING || v.st.phase == RR_WASHING) {
        answer(r, to_underlying(ModeBase::StatusCode::kInvalidInMode), "The dock is busy with the robot");
        return;
    }
    const uint8_t no = v.st.phase == RR_ERROR ? mt_start_refusal(v.st.error) : 0;
    const bool insists = mRefused && !passed(mRefused + pdMS_TO_TICKS(INSIST_MS));
    if (no && !insists) {
        mRefused = xTaskGetTickCount() | 1; // never 0
        const char *why = no == to_underlying(Code::kDustBinMissing)  ? "The dustbin is missing"
                          : no == to_underlying(Code::kDustBinFull)   ? "The dustbin is full"
                          : no == to_underlying(Code::kWaterTankEmpty) ? "The water tank is empty"
                                                                       : "The battery is low";
        answer(r, no, why);
        return;
    }
    mRefused = 0;
    if (!start(v.st)) {
        answer(r, to_underlying(ModeBase::StatusCode::kGenericFailure), kNoAnswer);
    }
}

// While it cleans too: Matter leaves that to the device, and the robot
// takes it.
void CleanMode::HandleChangeToMode(uint8_t mode, ModeResponse &r)
{
    r.status = to_underlying(ModeBase::StatusCode::kSuccess);
    ESP_LOGI(TAG, "Clean mode: %s", CLEAN_MODES[mode].label); // the cluster checked the number
    if (!chb_core_set_mode(s_id, CLEAN_MODES[mode].mode)) {
        answer(r, to_underlying(ModeBase::StatusCode::kGenericFailure), kNoAnswer);
        return;
    }
    s_mode_hold.on = true;
    s_mode_hold.want = mode;
    s_mode_hold.until = xTaskGetTickCount() + pdMS_TO_TICKS(HOLD_MS);
    wake(EV_HOLD);
}

void OpStateDelegate::HandlePauseStateCallback(OpError &err)
{
    ESP_LOGI(TAG, "Pause");
    if (!chb_core_do(s_id, CHB_DO_PAUSE)) {
        err.Set(to_underlying(OperationalState::ErrorStateEnum::kUnableToCompleteOperation));
        return;
    }
    expect(s_shown.cleaning, MT_PAUSED);
}

// On its dock this is a start: Apple Home's button for that sends Resume
// when it believes the robot to be in the middle of a job.
void OpStateDelegate::HandleResumeStateCallback(OpError &err)
{
    bool ok;
    if (s_shown.op == MT_PAUSED) {
        // Never a new start here, which would begin the rooms again.
        ESP_LOGI(TAG, "Go on cleaning");
        ok = chb_core_do(s_id, CHB_DO_RESUME);
        if (ok) {
            expect(true, MT_RUNNING);
        }
    } else {
        chb_vac_t v;
        ok = chb_core_vac(s_id, &v) && start(v.st);
    }
    if (!ok) {
        err.Set(to_underlying(OperationalState::ErrorStateEnum::kUnableToStartOrResume));
    }
}

void OpStateDelegate::HandleGoHomeCommandCallback(OpError &err)
{
    ESP_LOGI(TAG, "Return to the dock");
    chb_vac_t v;
    if (!chb_core_vac(s_id, &v) || !chb_core_do(s_id, CHB_DO_DOCK)) {
        err.Set(to_underlying(OperationalState::ErrorStateEnum::kUnableToCompleteOperation));
        return;
    }
    // One that has its mop washed is there already.
    if (!rr_phase_docked(v.st.phase)) {
        expect(false, MT_SEEKING);
    }
}

// ---- The robot's news --------------------------------------------------------------------------------

void report(uint32_t attr, esp_matter_attr_val_t v)
{
    const esp_err_t err = attribute::report(s_ep, PowerSource::Id, attr, &v);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Battery attribute %u not set: %s", static_cast<unsigned>(attr), esp_err_to_name(err));
    }
}

void push_battery(const rr_status_t &st)
{
    namespace Attr = PowerSource::Attributes;
    if (st.battery >= 0) {
        report(Attr::BatPercentRemaining::Id, esp_matter_nullable_uint8(static_cast<uint8_t>(st.battery * 2)));
        report(Attr::BatChargeLevel::Id, esp_matter_enum8(mt_charge_level(st.battery)));
    }
    report(Attr::BatChargeState::Id, esp_matter_enum8(mt_charge_state(&st)));
}

void push_mode(const chb_vac_t &v, bool refused)
{
    // Ends here even when the robot's mode turns out to have no name below.
    if (s_mode_hold.on && (refused || passed(s_mode_hold.until))) {
        s_mode_hold.on = false;
    }
    const rr_mode_t mode = rr_mode_of(&v.can, v.st.fan, v.st.water, v.st.route);
    uint8_t i = 0;
    while (i < N_CLEAN_MODES && CLEAN_MODES[i].mode != mode) {
        i++;
    }
    if (!s_clean.Has(i)) {
        return; // it didn't say, or something the list has no name for
    }
    if (s_mode_hold.on && i != s_mode_hold.want) {
        return;
    }
    s_mode_hold.on = false;
    if (!s_clean.Set(i)) {
        ESP_LOGW(TAG, "Clean mode %u not set", i);
    }
}

// Only while the robot is idle: Matter forbids it otherwise.
void push_rooms(const chb_rooms_t &now)
{
    uint32_t chosen[CHB_ROOMS_MAX];
    uint32_t n = 0;
    while (n < CHB_ROOMS_MAX && s_rooms->GetSelectedAreaByIndex(n, chosen[n])) {
        n++;
    }
    // All of them anew, since two rooms may have swapped their names. The
    // lock is held, so no controller sees a list half done.
    s_areas->ClearSupportedAreas();
    for (int i = 0; i < now.n; i++) {
        Area::AreaStructureWrapper a;
        Rooms::Wrap(Rooms::Named(now, i), a);
        if (!s_areas->AddSupportedArea(a)) {
            ESP_LOGW(TAG, "Room %u can't be shown", now.room[i].id);
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        if (s_rooms->IsSupportedArea(chosen[i])) {
            s_areas->AddSelectedArea(chosen[i]);
        }
    }
    if (n && !s_rooms->GetNumberOfSelectedAreas()) {
        s_chosen_anew = false; // none is left: nobody chose the whole home
    }
    ESP_LOGI(TAG, "%d rooms", now.n);
}

void push_room(int room)
{
    Nullable<uint32_t> now;
    if (s_shown.cleaning && room > 0 && s_rooms->IsSupportedArea(static_cast<uint32_t>(room))) {
        now.SetNonNull(static_cast<uint32_t>(room));
    }
    if (!s_areas->SetCurrentArea(now)) {
        ESP_LOGW(TAG, "Current room not set");
    }
}

// Brings the endpoint up to date. How long until it has to be looked at
// again although nothing happened.
TickType_t push(uint32_t why)
{
    static chb_vac_t v; // only this task's
    static chb_rooms_t rooms;
    // The core first: it has a lock of its own.
    const bool there = chb_core_vac(s_id, &v);
    if (there && (why & EV_ROOMS)) {
        chb_core_rooms(s_id, &rooms);
    }
    if (there && (why & EV_INFO)) {
        mt_set_label(v.name);
        if (!s_areas && (v.can.caps & RR_CAP_ROOMS)) {
            ESP_LOGW(TAG, "The robot cleans rooms: Matter shows them after a restart");
        }
    }

    lock::ScopedChipStackLock lock(portMAX_DELAY);
    if (there && (why & EV_INFO) && s_clean.Read(v.can)) {
        s_clean.Changed();
        push_mode(v, false);
    }
    // Without an answer the last values stay: Matter has no way to say that
    // the robot is gone while the bridge isn't.
    mt_view_t now;
    const bool known = there && v.seen && mt_view(&v.st, &now);
    if (known) {
        s_real = now;
    }
    const bool refused = why & EV_REFUSED;
    if (s_hold.on && (refused || passed(s_hold.until) || (known && mt_view_same(&s_real, &s_hold.want)))) {
        s_hold.on = false;
    }
    if (!s_hold.on) {
        show(s_real);
        if (known && s_shown.cleaning) {
            s_chosen_anew = false;
        }
    }
    if (known) {
        push_mode(v, refused);
        push_battery(v.st);
    } else if (s_mode_hold.on && passed(s_mode_hold.until)) {
        s_mode_hold.on = false;
    }
    if (s_areas) {
        s_rooms_changed = s_rooms_changed || ((why & EV_ROOMS) && there);
        if (s_rooms_changed && idle()) {
            s_rooms_changed = false;
            if (!s_rooms->Same(rooms)) {
                push_rooms(rooms);
            }
        }
        push_room(known ? v.room : 0);
    }
    if (known && v.done_s != s_done_s) {
        s_done_s = v.done_s;
        s_op.Get()->OnOperationCompletionDetected(0, chip::MakeOptional(Nullable<uint32_t>(v.st.time_s)));
    }

    TickType_t wait = portMAX_DELAY;
    const TickType_t t = xTaskGetTickCount();
    if (s_hold.on) {
        wait = passed(s_hold.until) ? 1 : s_hold.until - t;
    }
    if (s_mode_hold.on) {
        const TickType_t left = passed(s_mode_hold.until) ? 1 : s_mode_hold.until - t;
        wait = left < wait ? left : wait;
    }
    return wait;
}

void vac_task(void *arg)
{
    (void)arg;
    uint32_t why = EV_STATE | EV_INFO | EV_ROOMS; // what came before the subscription
    for (;;) {
        const TickType_t wait = push(why);
        why = 0;
        xTaskNotifyWait(0, UINT32_MAX, &why, wait);
    }
}

void on_core(chb_event_t ev, const char *id, const char *what, void *ctx)
{
    (void)what;
    (void)ctx;
    if (strcmp(id, s_id) != 0) {
        return;
    }
    switch (ev) {
    case CHB_EV_STATE:
        wake(EV_STATE);
        break;
    case CHB_EV_INFO:
        wake(EV_INFO);
        break;
    case CHB_EV_ROOMS:
        wake(EV_ROOMS);
        break;
    case CHB_EV_REFUSED:
        wake(EV_REFUSED);
        break;
    default:
        break;
    }
}

// The SDK has no such callback for Service Area. Called on Matter's task
// while it starts.
void init_areas(void *, uint16_t ep)
{
    if (s_areas) {
        return;
    }
    s_areas = chip::Platform::New<Area::Instance>(s_rooms, &s_area_delegate, ep,
                                                  chip::BitMask<Area::Feature>(Area::Feature::kMaps));
    const CHIP_ERROR e = s_areas ? s_areas->Init() : CHIP_ERROR_NO_MEMORY;
    if (e != CHIP_NO_ERROR) {
        ESP_LOGE(TAG, "No rooms: %" CHIP_ERROR_FORMAT, e.Format());
        chip::Platform::Delete(s_areas);
        s_areas = nullptr;
    }
}

bool add_rooms(endpoint_t *ep)
{
    void *room = heap_caps_malloc_prefer(sizeof(Rooms), 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                         MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    chb_rooms_t *r = static_cast<chb_rooms_t *>(calloc(1, sizeof(chb_rooms_t)));
    if (!room || !r) {
        free(room);
        free(r);
        return false;
    }
    s_rooms = new (room) Rooms();
    chb_core_rooms(s_id, r);
    for (int i = 0; i < r->n; i++) {
        s_rooms->Add(Rooms::Named(*r, i));
    }
    free(r);
    cluster::service_area::config_t cfg;
    cluster_t *c = cluster::service_area::create(ep, &cfg, CLUSTER_FLAG_SERVER);
    return c && cluster::service_area::feature::maps::add(c) == ESP_OK &&
           cluster::service_area::attribute::create_current_area(c, nullable<uint32_t>()) &&
           cluster::set_delegate_and_init_callback(c, init_areas, &s_area_delegate) == ESP_OK;
}

bool add_battery(endpoint_t *ep)
{
    // Not replaceable, and the robot doesn't clean while it charges.
    endpoint::power_source::config_t cfg;
    cluster::power_source::config_t &p = cfg.power_source;
    p.status = to_underlying(PowerSource::PowerSourceStatusEnum::kActive);
    strlcpy(p.description, "Battery", sizeof(p.description));
    p.feature_flags = cluster::power_source::feature::battery::get_id() |
                      cluster::power_source::feature::rechargeable::get_id();
    p.features.battery.bat_replaceability =
        to_underlying(PowerSource::BatReplaceabilityEnum::kNotReplaceable);
    p.features.rechargeable.bat_functional_while_charging = false;
    if (endpoint::power_source::add(ep, &cfg) != ESP_OK) {
        return false;
    }
    cluster_t *c = cluster::get(ep, PowerSource::Id);
    return c && cluster::power_source::attribute::create_bat_percent_remaining(
                    c, nullable<uint8_t>(), nullable<uint8_t>(0), nullable<uint8_t>(200));
}

} // namespace

// ---- For chb_matter.cpp ------------------------------------------------------------------

esp_err_t mt_vac_create(node_t *node, const chb_vac_t &v)
{
    strlcpy(s_id, v.id, sizeof(s_id));
    s_done_s = v.done_s;
    s_clean.Read(v.can);

    endpoint::robotic_vacuum_cleaner::config_t cfg;
    cfg.identify.identify_type = to_underlying(Identify::IdentifyTypeEnum::kAudibleBeep);
    cfg.rvc_run_mode.current_mode = RUN_IDLE;
    cfg.rvc_run_mode.delegate = static_cast<ModeBase::Delegate *>(&s_run);
    endpoint_t *ep = endpoint::robotic_vacuum_cleaner::create(node, &cfg, ENDPOINT_FLAG_NONE, NULL);
    if (!ep) {
        return ESP_ERR_NO_MEM;
    }
    s_ep = endpoint::get_id(ep);
    // The SDK leaves out the delegate of this one's configuration.
    cluster_t *op = cluster::get(ep, RvcOperationalState::Id);
    RvcOperationalState::Delegate *const op_delegate = &s_op;
    bool ok = op && cluster::set_delegate_and_init_callback(
                        op, cluster::delegate_cb::RvcOperationalStateDelegateInitCB, op_delegate) == ESP_OK;
    cluster::rvc_clean_mode::config_t clean;
    clean.delegate = static_cast<ModeBase::Delegate *>(&s_clean);
    ok = ok && cluster::rvc_clean_mode::create(ep, &clean, CLUSTER_FLAG_SERVER) && add_battery(ep) &&
         (!(v.can.caps & RR_CAP_ROOMS) || add_rooms(ep));
    return ok ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t mt_vac_run(void)
{
    {
        lock::ScopedChipStackLock lock(portMAX_DELAY);
        if (!s_op.Get()) {
            return ESP_ERR_INVALID_STATE;
        }
        // The run mode of before the restart was kept; the robot's own
        // follows with its first answer.
        show(s_real);
        chip::EndpointId self[] = {s_ep};
        (void)PowerSourceServer::Instance().SetEndpointList(s_ep, chip::Span<chip::EndpointId>(self));
    }
    if (xTaskCreate(vac_task, "chb_matter", 5120, NULL, 4, &s_task) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    chb_core_subscribe(on_core, NULL);
    wake(EV_STATE | EV_INFO | EV_ROOMS);
    return ESP_OK;
}

void mt_vac_locate(void)
{
    chb_core_do(s_id, CHB_DO_LOCATE);
}
