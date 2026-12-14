// Actual plugin implementation, linked to SDK mocks and an injected HTTP seam.
#include "../src/YAL_hoppiehelper.cpp"
#include <iostream>
#include <stdexcept>

namespace {
struct MockRef {
    std::string name, text;
    int types = xplmType_Data;
    bool writable = true;
    int value = 0;
    bool failReadAfterWrite = false;
    bool failReads = false;
    bool ignoreWrites = false;
    XPLMGetDatai_f readInt = nullptr;
    XPLMSetDatai_f writeInt = nullptr;
    XPLMGetDatab_f readData = nullptr;
    XPLMSetDatab_f writeData = nullptr;
    void* readContext = nullptr;
    void* writeContext = nullptr;
};
std::map<std::string, std::unique_ptr<MockRef>> refs;
std::string logOutput;
std::vector<std::string> writes;
double elapsed = 100;
auto steady = std::chrono::steady_clock::time_point{} + std::chrono::seconds(100);
int checks = 0;
void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) throw std::runtime_error(label);
}
MockRef* Ref(const std::string& name, int types = xplmType_Data) {
    auto& p = refs[name];
    if (!p) { p = std::make_unique<MockRef>(); p->name = name; p->types = types; }
    return p.get();
}
void Text(const std::string& name, const std::string& value) { Ref(name)->text = value; }
void Number(const std::string& name, int value) { Ref(name, xplmType_Int)->value = value; }
void Fixture() {
    XPluginDisable();
    ReapRetiredWorkers(true);
    refs.clear();
    for (auto& def : g_ownedDataRefs) { def.owned = false; def.ref = nullptr; def.slot = {}; }
    for (auto& def : g_configDataRefs) { def.owned = false; def.ref = nullptr; def.slot = {}; }
    g_dref = {};
    g_running = true;
    g_prereqsObserved = true;
    g_hoppiePassiveMode = false;
    g_restartRequired = g_configPinned = g_seenYalV1 = g_prefsReadFailed = false;
    g_transportConfig = {"PREFS", yal::Network::SayIntentions, "offline-test-key", true};
    g_pinnedConfig = {};
    g_providerPrefs = {};
    g_autarkMode = false;
    g_knownSecrets.clear();
    g_clock = [] { return steady; };
    g_transportCallsign.clear();
    g_transportAircraft.clear();
    RegisterConfigDataRefs();
    EnsureHoppieDataRefs();
    Number("YAL/hoppie/voice_seq", 0);
    Text("YAL/hoppie/voice_text", "");
    Number("YAL/hoppie/poll_count", 0);
    Number("YAL/hoppie/send_count", 0);
    Text("YAL/hoppie/last_error", "");
    Text("YAL/hoppie/last_http", "");
    Text("YAL/hoppie/status", "");
    FindDataRefs();
    SetDataRefString(g_dref.callsign, "DLH3210");
    SetDataRefBool(g_dref.comm_ready, true);
    g_commEstablished = true;
    g_siOutboxArmed = true;
    g_configState = "READY";
    logOutput.clear();
    writes.clear();
}
void Outbox(const std::string& packet, const std::string& to = "SERVER", const std::string& type = "inforeq") {
    SetDataRefString(g_dref.send_message_to, to);
    SetDataRefString(g_dref.send_message_type, type);
    SetDataRefString(g_dref.send_message_packet, packet);
}
HttpResult Result(JobType type, std::string body) {
    HttpResult r;
    r.type = type;
    r.ok = true;
    r.network = yal::Network::SayIntentions;
    r.lifecycleGeneration = g_lifecycleGeneration.load();
    r.transportGeneration = g_transportGeneration.load();
    r.response = std::move(body);
    r.httpCode = 200;
    return r;
}
void Deliver(HttpResult r) { g_results.push(std::move(r)); DrainResults(true); }
void CommitYal(const std::string& provider, const std::string& key, int seq = 1) {
    Number("YAL/hoppie/config_seq", 0);
    Text("YAL/hoppie/network", provider);
    Text("YAL/hoppie/si_logon", key);
    Text("YAL/hoppie/logon", provider == "HOPPIE" ? key : "");
    Number("YAL/hoppie/config_seq", seq);
}
void TestRegistrationLifecycle() {
    Fixture();
    UnregisterConfigDataRefs();
    const std::string collisionName = g_configDataRefs[2].name;
    auto* collision = Ref(collisionName);
    char name[256]{}, signature[256]{}, description[256]{};
    Check(XPluginStart(name, signature, description) == 0, "configuration ref collision fails startup");
    Check(XPLMFindDataRef(g_configDataRefs[2].name) == collision, "foreign ref survives failed startup");
    for (const auto& def : g_configDataRefs) {
        Check(!def.owned && !def.ref, "failed startup releases all owned configuration callbacks");
        if (std::string(def.name) != collisionName)
            Check(!XPLMFindDataRef(def.name), "failed startup removes partial configuration surface");
    }
    refs.erase(collisionName);
    Check(XPluginStart(name, signature, description) == 1, "clean configuration registration succeeds");
    Check(XPLMGetDatai(XPLMFindDataRef("YAL/hoppie/helper_api_version")) == 1, "helper API version exposed");
    XPluginDisable();
    for (const auto& def : g_configDataRefs)
        Check(def.owned && XPLMFindDataRef(def.name) && !XPLMCanWriteDataRef(def.ref),
            "read-only configuration refs survive disable");
    XPluginStop();
    for (const auto& def : g_configDataRefs)
        Check(!XPLMFindDataRef(def.name), "configuration refs removed on stop");
    // The following fixture simulates a fresh load, not Disable after unload.
    g_dref = {};
}
void TestConfig() {
    Fixture();
    g_transportConfig = {};
    Number("YAL/hoppie/config_seq", 0);
    Text("YAL/hoppie/logon", "old-key");
    RefreshTransportConfiguration();
    Check(!g_transportConfig.valid && !g_configPinned, "incomplete startup cannot pin Hoppie");
    CommitYal("SAYINTENTIONS", "first-key");
    RefreshTransportConfiguration();
    Check(g_transportConfig.valid && GetActiveLogon() == "first-key", "committed SI snapshot");
    PinTransportConfig();
    CommitYal("SAYINTENTIONS", "second-key", 1);
    RefreshTransportConfiguration();
    Check(g_restartRequired && GetActiveLogon().empty(), "same seq changed key requires restart");
    Check(g_configDataRefs[1].slot.text == "SAYINTENTIONS", "actual provider stays pinned");
    XPluginDisable();
    Check(g_restartRequired && g_configPinned, "disable retains pin and latch");
    Fixture();
    CommitYal("SAYINTENTIONS", "first-key");
    RefreshTransportConfiguration(); PinTransportConfig();
    Number("YAL/hoppie/config_seq", 0);
    RefreshTransportConfiguration();
    Check(!g_restartRequired && !g_transportConfig.valid, "incomplete snapshot suspends");
    CommitYal("SAYINTENTIONS", "first-key");
    RefreshTransportConfiguration();
    Check(g_transportConfig.valid && !g_restartRequired, "identical rebind resumes");
    CommitYal("SAYINTENTIONS", "");
    RefreshTransportConfiguration();
    Check(g_restartRequired && !g_transportConfig.valid, "active clear stops old key");
    Fixture();
    CommitYal("SAYINTENTIONS", "first-key");
    RefreshTransportConfiguration();
    refs.erase("YAL/hoppie/config_seq"); refs.erase("YAL/hoppie/network"); refs.erase("YAL/hoppie/si_logon");
    Text("YAL/hoppie/logon", "legacy-key");
    RefreshTransportConfiguration();
    Check(!g_transportConfig.valid && g_configState == "WAIT_REBIND", "no legacy downgrade after v1");
    Fixture();
    Text("YAL/hoppie/logon", "legacy-key");
    RefreshTransportConfiguration();
    Check(g_transportConfig.valid && g_transportConfig.network == yal::Network::Hoppie, "old YAL works");
    Fixture();
    g_autarkMode = true;
    g_providerPrefs = yal::ParseProviderPrefs("network=SAYINTENTIONS\nhoppie_logon=old\nsi_logon=standalone\nlogon=\n");
    RefreshTransportConfiguration();
    Check(g_transportConfig.valid && GetActiveLogon() == "standalone", "standalone SI no YAL");
    PinTransportConfig();
    g_prefsReadFailed = true;
    RefreshTransportConfiguration();
    Check(!g_transportConfig.valid && !g_restartRequired, "read failure suspends without fallback");
    g_prefsReadFailed = false;
    RefreshTransportConfiguration();
    Check(g_transportConfig.valid, "same profile resumes after read failure");
    std::string text;
    Text("test/key", std::string("abc\0hidden", 10));
    Check(!ReadConfigString(Ref("test/key"), &text), "embedded NUL rejected");
    Text("test/key", std::string(257, 'x'));
    Check(!ReadConfigString(Ref("test/key"), &text), "full key cannot be truncated");
}
void TestTakeover() {
    Fixture();
    g_siOutboxArmed = false;
    Outbox("METAR EDDF");
    Check(!ObserveSiOutbox(true) && !g_waitingWeather, "occupied startup not sent");
    Check(!GetDataRefString(g_dref.send_message_packet).empty(), "startup mailbox not erased");
    Outbox("", "", ""); ObserveSiOutbox(true);
    Outbox("METAR EDDF");
    Check(ObserveSiOutbox(true) && g_waitingWeather, "weather captured");
    Check(GetDataRefString(g_dref.send_message_packet).empty(), "takeover clears physical request");
    const auto id = g_waitingWeather->weatherId;
    const auto deadline = g_waitingWeather->deadline;
    Check(deadline == steady + std::chrono::seconds(15), "deadline starts observation");
    Outbox("METAR EDDF"); ObserveSiOutbox(true);
    Check(g_waitingWeather->weatherId != id, "identical new request is distinct");
    Outbox("hello", "EDYY", "telex"); ObserveSiOutbox(true);
    Check(g_waitingSiSend && g_waitingSiSend->packet == "hello", "ordinary send captured");
    auto done = Result(JobType::Send, "ok");
    done.requestTo = "EDYY"; done.requestMsgType = "telex"; done.requestPacket = "hello";
    Outbox("hello", "EDYY", "telex");
    Deliver(done);
    Check(GetDataRefString(g_dref.send_message_packet) == "hello", "completion cannot clear new same tuple");
    Check(!ObserveSiOutbox(true), "full waiting send preserves backpressure");
    Fixture();
    Outbox("METAR EDDF"); SetDataRefString(g_dref.send_queue, "also occupied");
    Check(!ObserveSiOutbox(true) && !g_waitingWeather, "dual representation blocked");
    Fixture();
    Outbox("METAR EDDF");
    Ref("hoppiebridge/send_message_packet")->writable = false;
    Check(!ObserveSiOutbox(true) && !g_waitingWeather, "failed clear cannot dispatch");
    Check(GetDataRefString(g_dref.send_message_to) == "SERVER"
        && GetDataRefString(g_dref.send_message_type) == "inforeq", "writeability preflight preserves entire tuple");
    Fixture();
    SetDataRefString(g_dref.poll_message_packet, "partial inbox");
    Outbox("METAR EDDF");
    Check(ObserveSiOutbox(true) && !g_waitingWeather, "busy weather retired not queued");
    Check(GetDataRefString(g_dref.send_message_packet).empty(), "busy request not retriggered");
}
void TestWeatherDelivery() {
    Fixture();
    auto r = Result(JobType::Weather, "{\"metar\":\"EDDF 141200Z 00000KT CAVOK\"}");
    r.weatherId = ++g_weatherId; g_activeWeatherId = r.weatherId;
    r.station = "EDDF"; r.deadline = steady + std::chrono::seconds(15);
    Deliver(r);
    const auto packet = GetDataRefString(g_dref.poll_message_packet);
    Check(packet == "EDDF METAR REPORT EDDF 141200Z 00000KT CAVOK", "fixed info envelope");
    Check(GetDataRefString(g_dref.poll_message_from) == "acars" && GetDataRefString(g_dref.poll_message_type) == "info", "typed INFO metadata");
    Check(GetDataRefString(g_dref.poll_queue) == "{\"response\":\"" + JsonEscape(packet) + "\"}", "raw equals packet escaped once");
    Check(XPLMGetDatai(g_dref.voice_seq) == 1, "one publication voice commit");
    const auto textWrite = std::find(writes.begin(), writes.end(), "YAL/hoppie/voice_text");
    const auto seqWrite = std::find(writes.begin(), writes.end(), "YAL/hoppie/voice_seq");
    Check(textWrite != writes.end() && seqWrite > textWrite, "voice seq follows complete text");
    SetDataRefBool(g_dref.poll_queue_clear, true); ClearInboxIfRequested();
    r.weatherId = ++g_weatherId; g_activeWeatherId = r.weatherId;
    Deliver(r);
    Check(XPLMGetDatai(g_dref.voice_seq) == 2, "identical separate weather not deduped");
    Deliver(r);
    Check(g_pendingInbox.empty() && XPLMGetDatai(g_dref.voice_seq) == 2, "busy weather not delayed");
    SetDataRefBool(g_dref.poll_queue_clear, true); ClearInboxIfRequested();
    r.deadline = steady;
    Deliver(r);
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "expired weather not published");
    r.deadline = steady + std::chrono::seconds(15); ++g_weatherId;
    Deliver(r);
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "superseded weather not published");
    r.weatherId = g_weatherId; r.transportGeneration--;
    Deliver(r);
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "stale generation not published");
    Fixture();
    refs.erase("YAL/hoppie/voice_text");
    r = Result(JobType::Weather, "{\"atis\":\"LOGOFF\"}");
    r.weatherKind = yal::WeatherKind::Atis; r.station = "EDDF";
    r.weatherId = ++g_weatherId; r.deadline = steady + std::chrono::seconds(15);
    Deliver(r);
    Check(GetDataRefString(g_dref.poll_message_packet) == "EDDF ATIS REPORT LOGOFF", "ATIS cannot be session control");
    Check(XPLMGetDatai(g_dref.voice_seq) == 0, "partial voice capability cannot commit stale text");
}
void TestProtocolAndFences() {
    Fixture();
    for (const auto& good : {"ok", "OK", "ok {EDYY cpdlc {/data2/1//N/TEST}}", "ok {a info {{nested}}} {b telex {hello}}"}) {
        Check(IsValidSiAcarsResponse(good), "valid complete SI grammar");
    }
    for (const auto& bad : {"ok garbage", "<html>ok</html>", "{}", "ok {a info {test}} junk", "ok {broken {a info {text}}}"}) {
        Check(!IsValidSiAcarsResponse(bad), "invalid complete SI grammar");
    }
    Deliver(Result(JobType::Poll, "OK"));
    Check(g_pendingInbox.empty() && GetDataRefString(g_dref.poll_queue).empty(), "ACK never occupies inbox");
    Check(XPLMGetDatai(g_dref.voice_seq) == 0, "ACK no voice");
    g_commEstablished = false;
    Deliver(Result(JobType::Poll, "<html>not an ACK</html>"));
    Check(!g_commEstablished && g_consecutiveFailures == 1, "invalid HTTP200 cannot establish comm");
    Deliver(Result(JobType::Send, "error {offline-test-key}"));
    Check(GetDataRefString(g_dref.last_error) == "Send rejected", "rejection body never published to diagnostics");
    RememberSecret("offline-test-key");
    LogAlways("reflected offline-test-key");
    Check(logOutput.find("offline-test-key") == std::string::npos, "secret diagnostic redaction");
    auto stale = Result(JobType::Poll, "ok {EDYY telex {stale}}");
    CancelNetwork(); Deliver(stale);
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "stale result no inbox");
    g_transportConfig.valid = true;
    g_prereqsObserved = true;
    QueueInboundMessage("response", "ok {acars info {same}}", "SERVER", "inforeq", "METAR EDDF");
    Check(XPLMGetDatai(g_dref.voice_seq) == 1, "direct payload delivered");
    SetDataRefBool(g_dref.poll_queue_clear, true); ClearInboxIfRequested();
    QueueInboundMessage("poll", "ok {acars info {same}}");
    Check(GetDataRefString(g_dref.poll_queue).empty(), "one cross-origin echo suppressed");
    QueueInboundMessage("poll", "ok {acars info {same}}");
    Check(XPLMGetDatai(g_dref.voice_seq) == 2, "second poll not broadly suppressed");
}

void TestReviewRegressions() {
    Fixture();
    Outbox("METAR EDDF");
    auto* out = Ref("hoppiebridge/send_message_packet");
    out->writable = false;
    out->failReadAfterWrite = true;
    Check(!ObserveSiOutbox(true) && !g_waitingWeather, "failed read cannot confirm ignored clear");
    out->failReads = false;
    Check(GetDataRefString(g_dref.send_message_packet) == "METAR EDDF", "failed confirmation retains physical tuple");
    Fixture();
    Outbox("METAR EDDF");
    out = Ref("hoppiebridge/send_message_packet");
    out->ignoreWrites = out->failReadAfterWrite = true;
    Check(!ObserveSiOutbox(true) && g_failedSiTakeover && !g_waitingWeather, "unexpected failed clear retains recovery snapshot");
    out->ignoreWrites = out->failReadAfterWrite = out->failReads = false;
    Check(!ObserveSiOutbox(true), "partial failed takeover retired without dispatch");
    Check(GetDataRefString(g_dref.send_message_packet).empty(), "matching partial remainder repaired");
    ObserveSiOutbox(true);
    Check(!g_failedSiTakeover && g_siOutboxArmed && !g_waitingWeather, "checked empty boundary rearms without replaying failed snapshot");
    Outbox("METAR EDDM");
    Check(ObserveSiOutbox(true) && g_waitingWeather->station == "EDDM", "new request works after recovery");
    Fixture();
    SetDataRefString(g_dref.send_queue, "this is not an envelope");
    ObserveSiOutbox(true);
    Check(GetDataRefString(g_dref.send_queue).empty(), "malformed raw retired once");
    Outbox("METAR EDDF");
    Check(ObserveSiOutbox(true) && g_waitingWeather, "malformed raw cannot block later structured request");
    Fixture();
    QueueInboundMessage("poll", "ok {a telex {A}} {b telex {B}}");
    Check(g_pendingInbox.size() == 1, "B pending behind A");
    SetDataRefBool(g_dref.poll_queue_clear, true); ClearInboxIfRequested();
    QueueInboundMessage("poll", "ok {c telex {C}}");
    DeliverQueuedInboxIfEmpty();
    Check(GetDataRefString(g_dref.poll_message_packet) == "B", "new C cannot overtake pending B");
    SetDataRefBool(g_dref.poll_queue_clear, true); ClearInboxIfRequested();
    DeliverQueuedInboxIfEmpty();
    Check(GetDataRefString(g_dref.poll_message_packet) == "C", "C stays after B");
    Fixture();
    CommitYal("SAYINTENTIONS", "first-key"); RefreshTransportConfiguration(); PinTransportConfig();
    auto stale = Result(JobType::Poll, "ok {a telex {stale}}");
    auto old = std::move(refs["YAL/hoppie/config_seq"]); refs.erase("YAL/hoppie/config_seq");
    Number("YAL/hoppie/config_seq", 1); RefreshTransportConfiguration();
    Check(!g_restartRequired && stale.transportGeneration != g_transportGeneration.load(), "identical recreated bindings invalidate old work without restart");
    Deliver(stale);
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "old binding result cannot publish");
    Fixture();
    QueueInboundMessage("poll", "ok {a telex {A}} {b telex {B}}");
    SetDataRefBool(g_dref.poll_queue_clear, true); ClearInboxIfRequested();
    g_prereqsObserved = false;
    DeliverQueuedInboxIfEmpty();
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "power-off final publisher fenced");
    Fixture();
    auto wx = Result(JobType::Weather, "{\"atis\":\"TEST\"}");
    wx.weatherKind = yal::WeatherKind::Atis; wx.station = "EDDF";
    wx.weatherId = ++g_weatherId; wx.deadline = steady + std::chrono::seconds(15);
    auto update = Result(JobType::UpdateScan, ""); update.lifecycleGeneration--;
    g_results.push(wx); g_results.push(update); DrainResults(true);
    Check(GetDataRefString(g_dref.poll_message_packet) == "EDDF ATIS REPORT TEST", "unrelated updater completion cannot discard weather");
    Fixture();
    wx.transportGeneration = g_transportGeneration; wx.lifecycleGeneration = g_lifecycleGeneration;
    wx.weatherId = ++g_weatherId;
    g_results.push(wx); g_results.push(Result(JobType::Poll, "OK")); DrainResults(true);
    Check(GetDataRefString(g_dref.poll_message_packet) == "EDDF ATIS REPORT TEST", "ACK-only completion cannot discard weather");
}

void TestWorkerCancellation() {
    Fixture();
    std::mutex mutex;
    std::condition_variable changed;
    bool entered = false, release = false;
    std::atomic<int> calls{0};
    g_httpExecutor = [&](const yal::http::Request& request) {
        ++calls;
        {
            std::unique_lock<std::mutex> lock(mutex);
            entered = true; changed.notify_all();
            changed.wait(lock, [&] { return release; });
        }
        Check(request.cancelled(), "running request observes invalidation");
        return yal::http::Result{true, true, "ok {a telex {stale}}", "", 200};
    };
    HttpJob job; job.type = JobType::Send; job.logon = "offline-test-key";
    job.from = "DLH3210"; job.to = "EDYY"; job.msg_type = "telex"; job.packet = "one";
    EnqueueJob(job);
    {
        std::unique_lock<std::mutex> lock(mutex);
        Check(changed.wait_for(lock, std::chrono::seconds(5), [&] { return entered; }), "worker entered injected transport");
    }
    job.packet = "two"; EnqueueJob(job);
    CancelNetwork();
    {
        std::lock_guard<std::mutex> lock(mutex); release = true;
    }
    changed.notify_all();
    XPluginDisable(); ReapRetiredWorkers(true);
    Check(calls.load() == 1, "unadmitted second job never dispatched");
    DrainResults(true);
    Check(GetDataRefString(g_dref.poll_message_packet).empty(), "late worker result has no effects");
    Check(!g_netWorker.joinable() && g_retiredNetWorkers.empty(), "all networking workers joined");
    Check(g_configPinned && !g_running, "pin survives disable");
    g_httpExecutor = yal::http::Execute;
    for (int i = 0; i < 100; ++i) {
        g_running = true;
        EnsureNetworkWorker();
        XPluginDisable(); ReapRetiredWorkers(true);
        Check(g_retiredNetWorkers.empty(), "idle wait-entry/stop race joins");
    }
}
} // namespace

extern "C" {
void XPLMDebugString(const char* s) { logOutput += s; }
XPLMDataRef XPLMFindDataRef(const char* name) { auto i = refs.find(name); return i == refs.end() ? nullptr : i->second.get(); }
XPLMDataTypeID XPLMGetDataRefTypes(XPLMDataRef r) { return r ? static_cast<MockRef*>(r)->types : 0; }
int XPLMCanWriteDataRef(XPLMDataRef r) { return r && static_cast<MockRef*>(r)->writable; }
int XPLMGetDatai(XPLMDataRef r) { auto* p = static_cast<MockRef*>(r); return !p ? 0 : (p->readInt ? p->readInt(p->readContext) : p->value); }
void XPLMSetDatai(XPLMDataRef r, int v) { auto* p = static_cast<MockRef*>(r); if (!p || !p->writable) return; writes.push_back(p->name); if (p->writeInt) p->writeInt(p->writeContext, v); else p->value = v; }
void XPLMSetDataf(XPLMDataRef r, float v) { XPLMSetDatai(r, static_cast<int>(v)); }
void XPLMSetDatad(XPLMDataRef r, double v) { XPLMSetDatai(r, static_cast<int>(v)); }
int XPLMGetDatab(XPLMDataRef r, void* out, int offset, int count) {
    auto* p = static_cast<MockRef*>(r); if (!p) return 0;
    if (p->readData) return p->readData(p->readContext, out, offset, count);
    if (!out) return static_cast<int>(p->text.size());
    if (p->failReads) return 0;
    if (offset < 0 || static_cast<size_t>(offset) >= p->text.size()) return 0;
    count = std::min(count, static_cast<int>(p->text.size()) - offset);
    std::memcpy(out, p->text.data() + offset, count); return count;
}
void XPLMSetDatab(XPLMDataRef r, void* value, int offset, int count) {
    auto* p = static_cast<MockRef*>(r); if (!p) return;
    if (p->failReadAfterWrite) p->failReads = true;
    if (!p->writable || p->ignoreWrites) return;
    writes.push_back(p->name);
    if (p->writeData) p->writeData(p->writeContext, value, offset, count);
    else { if (offset == 0) p->text.clear(); p->text.resize(offset + count); std::memcpy(&p->text[offset], value, count); }
}
XPLMDataRef XPLMRegisterDataAccessor(const char* name, XPLMDataTypeID type, int writable,
    XPLMGetDatai_f ri, XPLMSetDatai_f wi, XPLMGetDataf_f, XPLMSetDataf_f,
    XPLMGetDatad_f, XPLMSetDatad_f, XPLMGetDatavi_f, XPLMSetDatavi_f,
    XPLMGetDatavf_f, XPLMSetDatavf_f, XPLMGetDatab_f rb, XPLMSetDatab_f wb, void* rc, void* wc) {
    auto* p = Ref(name, type); p->writable = writable != 0; p->readInt = ri; p->writeInt = wi;
    p->readData = rb; p->writeData = wb; p->readContext = rc; p->writeContext = wc; return p;
}
void XPLMUnregisterDataAccessor(XPLMDataRef r) { if (r) refs.erase(static_cast<MockRef*>(r)->name); }
float XPLMGetElapsedTime() { return static_cast<float>(elapsed); }
XPLMPluginID XPLMFindPluginBySignature(const char*) { return 1; }
void XPLMGetPrefsPath(char* path) { std::strcpy(path, "/offline-test-not-installed/preferences/X-Plane.prf"); }
void XPLMGetSystemPath(char* path) { std::strcpy(path, "/offline-test-not-installed/"); }
void XPLMGetNthAircraftModel(int, char* name, char* path) { std::strcpy(name, "b738.acf"); std::strcpy(path, "/offline-test-not-installed/b738.acf"); }
XPLMCommandRef XPLMFindCommand(const char*) { return nullptr; }
void XPLMCommandOnce(XPLMCommandRef) {}
void XPLMRegisterFlightLoopCallback(XPLMFlightLoop_f, float, void*) {}
void XPLMUnregisterFlightLoopCallback(XPLMFlightLoop_f, void*) {}
XPLMWindowID XPLMCreateWindowEx(XPLMCreateWindow_t*) { return nullptr; }
void XPLMDestroyWindow(XPLMWindowID) {}
void XPLMSetWindowPositioningMode(XPLMWindowID, XPLMWindowPositioningMode, int) {}
void XPLMSetWindowGeometry(XPLMWindowID, int, int, int, int) {}
void XPLMSetWindowIsVisible(XPLMWindowID, int) {}
int XPLMGetWindowIsVisible(XPLMWindowID) { return 0; }
void XPLMGetWindowGeometry(XPLMWindowID, int* l, int* t, int* r, int* b) { *l = 0; *t = 600; *r = 800; *b = 0; }
void XPLMGetScreenBoundsGlobal(int* l, int* t, int* r, int* b) { *l = 0; *t = 600; *r = 800; *b = 0; }
void XPLMGetFontDimensions(XPLMFontID, int* w, int* h, int* d) { *w = 8; *h = 12; *d = 0; }
void XPLMDrawTranslucentDarkBox(int, int, int, int) {}
void XPLMDrawString(float*, int, int, const char*, int*, XPLMFontID) {}
}

int main() {
    try {
        TestRegistrationLifecycle(); TestConfig(); TestTakeover(); TestWeatherDelivery(); TestProtocolAndFences();
        TestReviewRegressions(); TestWorkerCancellation();
        XPluginDisable(); ReapRetiredWorkers(true);
        std::cout << "runtime: " << checks << " checks passed\n";
    } catch (const std::exception& e) {
        XPluginDisable(); ReapRetiredWorkers(true);
        std::cerr << "FAIL after " << checks << ": " << e.what() << '\n'; return 1;
    }
}
