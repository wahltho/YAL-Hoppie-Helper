-- Offline qualification of extracted, unmodified .35 functions, not a simulator.
-- Usage: lua test_stock_consumer.lua <original-B738.a_fms.lua> <decoder-fixture-file>
-- Original .35 SHA-256 (also verify externally when provisioning the fixture):
-- ff313b0e88c62845ad1c4a2b1f4bd599f57d8799e8d6707bfc10a3369fd63a8e
-- Byte count plus FNV-1a below pin the complete input without a shell dependency.
local checks, scenarios = 0, 0

local function check(condition, message)
    checks = checks + 1
    assert(condition, message)
end

local function read_file(path, limit)
    local file = assert(io.open(path, "rb"), "required fixture unavailable: " .. path)
    local data = assert(file:read(limit + 1), "cannot read required fixture: " .. path)
    assert(file:close())
    assert(#data <= limit, "fixture exceeds size limit: " .. path)
    return data
end

local function fnv1a(text)
    local hash = 2166136261
    for i = 1, #text do hash = ((hash ~ text:byte(i)) * 16777619) & 0xffffffff end
    return hash
end

local function extract(source, name)
    local marker = "\nfunction " .. name .. "("
    local start = assert(source:find(marker, 1, true), "missing stock function: " .. name)
    assert(not source:find(marker, start + #marker, true), "duplicate stock function: " .. name)
    local finish = assert(source:find("\nend\n", start, true), "missing function end: " .. name)
    local next_function = source:find("\nfunction ", start + #marker, true)
    assert(not next_function or next_function > finish, "ambiguous function boundary: " .. name)
    return source:sub(start + 1, finish + 4)
end

local expected_fixtures = {
    logon = {"atis", "report", "EDDF ATIS REPORT LOGON ACCEPTED"},
    logoff = {"atis", "report", "EDDF ATIS REPORT LOGOFF"},
    terminated = {"atis", "report", "EDDF ATIS REPORT CONTROLLER TERMINATED CPDLC"},
    direct = {"atis", "report", "EDDF ATIS REPORT PROCEED DIRECT TO NERDU"},
    nested = {"atis", "report", "EDDF ATIS REPORT {OTHER cpdlc {LOGOFF}}"},
    normalized = {"atis", "report", "EDDF ATIS REPORT PROCEED DIRECT TO NERDU"},
    atis = {"atis", "report", "EDDF ATIS REPORT EDDF INFORMATION A WIND 240/05 QNH 1013"},
    no_atis = {"atis", "no_data", "EDDF ATIS REPORT UNAVAILABLE"},
    no_metar = {"metar", "no_data", "EDDF METAR REPORT UNAVAILABLE"},
    metar = {"metar", "report", "EDDF METAR REPORT EDDF 141200Z 24005KT CAVOK 10/05 Q1013"},
}

local function read_fixtures(path)
    local wire = read_file(path, 65536)
    check(wire:sub(-1) == "\n", "complete fixture file required")
    local fixtures, seen = {}, {}
    local line_number = 0
    for line in wire:gmatch("([^\n]*)\n") do
        line_number = line_number + 1
        if line_number == 1 then
            check(line == "YAL_SI_WEATHER_FIXTURES_V1", "fixture schema version")
        else
            local name, kind, code, hex = line:match("^([%w_]+)\t([%w_]+)\t([%w_]+)\t([0-9a-f]+)$")
            check(name ~= nil and #hex % 2 == 0, "invalid fixture line")
            local expected = expected_fixtures[name]
            check(expected ~= nil and not seen[name], "unknown or duplicate fixture: " .. tostring(name))
            local packet = hex:gsub("..", function(byte) return string.char(tonumber(byte, 16)) end)
            check(kind == expected[1] and code == expected[2] and packet == expected[3],
                  "decoder output mismatch: " .. name)
            seen[name] = true
            fixtures[#fixtures + 1] = {name = name, kind = kind, packet = packet}
        end
    end
    for name in pairs(expected_fixtures) do check(seen[name], "missing fixture: " .. name) end
    return fixtures, seen
end

local function new_environment(functions)
    -- Only simulator/UI boundaries are mocked. Protocol, mailbox dispatch, stores,
    -- METAR request gating and direct-to recognition use original function bodies.
    local env = {
        string = string, math = math, tonumber = tonumber,
        B738DR_cpdlc = 2, cpdlc_old = 2, B738DR_cmu = 1, cmu_old = 1,
        B738DR_com3_data = 1, B738DR_online_network = 0,
        HBDR_ready = 2, HBDR_comm_ready = 1, HBDR_poll_queue_clear = 0,
        HBDR_poll_message_from = "acars", HBDR_poll_message_type = "info",
        HBDR_poll_message_packet = "", HBDR_poll_send_message_to = "",
        HBDR_poll_send_message_type = "", HBDR_poll_send_message_packet = "",
        atc_send_buf_n = 1, atc_send_buf = "", atc_atis_state = 0,
        atc_req_atis_icao2 = "EDDF", atc_req_atis_icao3 = "EDDF", atc_req_atis_opt2 = 1,
        atc_logon = "EDYY", atc_logon_mod = "EDYY", atc_logon_state = 5,
        atc_logon_timer = 0, atc_logoff_timer = 0, atc_atis_req_n = 1,
        atc_resp_state = 0, atc_resp_state_idx = 0, page_atc_log = 1,
        atc_msg_n = 0, atc_msg_log_cur = 0, receive_msg = 0,
        acars_msg_n = 0, acars_msg_received = 0, acars_metar_req_n = 1,
        acars_atis_req_n = 1, acars_atis_status = 11,
        acars_metar_icao = "EDDF", acars_metar_icao2 = "EDDM", acars_metar_icao3 = "----",
        acars_metar_req_send = {0, 0, 0}, acars_timeout_timer = 30,
        acars_msg_log_cur = 0, acars_msg_log_cur2 = 0, acars_msg_log_curn = 0,
        acars_msg_log_curn_mem = 0, acars_msg_log_curn_mem2 = 0,
        simDR_zulu_hours = 12, simDR_zulu_minutes = 34, SIM_PERIOD = 0,
        ding_dong_timer = 0, rte12_act = 0, ref_icao = "EDDF", des_icao = "EDDM",
        atc_ref_icao = "****", atc_des_icao = "****", atc_flt_num = "--------",
        flt_num_x = "DLH3210", hbdr_callsign_old = "DLH3210",
        atc_ref_icao2 = "****", atc_des_icao2 = "****", atc_req_dep_stand = "*****",
        ref_gate = "-----", atc_facility = "****", atis_req_atis_icao = "****",
        act_page_buf = 1, legs_delete = 0, atc_proc_dir = "",
        ATC_MESSAGE = "ATC_MESSAGE", ATC_UPLINK = "ATC_UPLINK",
        ATC_COMM_TERMINATED = "ATC_COMM_TERMINATED", fmc_message_num = 0,
        fmc_message_num2 = 0, events = {},
    }
    for _, name in ipairs({
        "atc_msg_cpdlc_dn", "atc_msg_cpdlc_up", "atc_msg_rsp", "atc_msg_txt",
        "atc_msg_time", "atc_msg_from", "atc_msg_status", "atc_msg_rcv_snd", "atc_msg_timer",
        "acars_msg_txt", "acars_msg_from", "acars_msg_vwd", "acars_msg_sent",
    }) do env[name] = {} end
    env.B738_emergency = function() end
    env.add_fmc_msg = function(message) env.events[#env.events + 1] = message end
    env.delete_fmc_msg = function() error("unexpected FMC message deletion") end
    env.send_vatsim_atis = function() error("unexpected ATIS fallback send") end
    env.send_ivao_atis = function() error("unexpected ATIS fallback send") end
    setmetatable(env, {__index = function(_, name) error("unmocked stock global: " .. name, 2) end})
    for name, body in pairs(functions) do
        assert(load(body, "@stock-.35/" .. name, "t", env))()
    end
    return env
end

local function unchanged_session(env, label)
    check(env.atc_logon_state == 5 and env.atc_logon_mod == "EDYY" and
          env.atc_logon == "EDYY" and env.atc_logon_timer == 0, label .. ": session unchanged")
    for _, event in ipairs(env.events) do
        check(event ~= env.ATC_COMM_TERMINATED, label .. ": no termination event")
    end
end

local function stored_information(env, packet, source, label)
    if source == 2 then
        check(env.atc_msg_n == 1 and env.acars_msg_n == 0, label .. ": ATC info store")
        check(env.atc_msg_txt[1] == packet and env.atc_msg_rsp[1] == 0, label .. ": exact informational text")
        check(env.atc_msg_timer[1] == 0, label .. ": no reply timer")
        env.fmc_atc_uplink(1)
        check(env.atc_proc_dir == "" and env.atc_uplink_pending_menu == 0, label .. ": no direct-to/reply UI")
    else
        check(env.acars_msg_n == 1 and env.atc_msg_n == 0, label .. ": ACARS info store")
        check(env.acars_msg_txt[1] == " " .. packet, label .. ": exact normalized ACARS text")
        check(env.acars_msg_received == 1, label .. ": ACARS receipt")
    end
    unchanged_session(env, label)
end

local function run_case(functions, fixture)
    for _, source in ipairs({2, 3}) do
        local env = new_environment(functions)
        env.receive_msg = source == 3 and (fixture.kind == "metar" and 1 or 2) or 3
        env.parse_cpdlc("/data2/99//N/" .. fixture.packet, "EDDF", source)
        stored_information(env, fixture.packet, source, fixture.name .. "/parse/source" .. source)
        scenarios = scenarios + 1
    end
    for _, role in ipairs({fixture.kind == "metar" and 1 or 2, 3}) do
        local env = new_environment(functions)
        env.receive_msg = role
        env.atc_atis_state = fixture.kind == "atis" and 2 or 0
        env.HBDR_poll_message_packet = fixture.packet
        env.B738_atc_comm()
        stored_information(env, fixture.packet, role == 3 and 2 or 3, fixture.name .. "/info/role" .. role)
        check(env.HBDR_poll_queue_clear == 1, fixture.name .. ": inbox acknowledged")
        check(env.HBDR_poll_send_message_packet == "", fixture.name .. ": no fallback request")
        if role == 3 then check(env.receive_msg == 0, fixture.name .. ": ATC request released") end
        if fixture.kind == "atis" then check(env.atc_atis_state == 0, fixture.name .. ": ATIS terminal") end
        scenarios = scenarios + 1
    end
end

local function negative_controls(functions)
    for _, mode in ipairs({"parse", "info"}) do
        local env = new_environment(functions)
        if mode == "parse" then
            env.parse_cpdlc("/data2/99//N/LOGOFF", "EDDF", 2)
        else
            env.receive_msg = 3
            env.atc_atis_state = 2
            env.HBDR_poll_message_packet = "LOGOFF"
            env.B738_atc_comm()
        end
        check(env.atc_logon_state == 0 and env.atc_logon_mod == "--------", mode .. ": raw LOGOFF detected")
        check(env.events[1] == env.ATC_COMM_TERMINATED, mode .. ": real termination function reached")
        check(env.atc_msg_n == 0 and env.acars_msg_n == 0, mode .. ": raw LOGOFF not stored as information")
        scenarios = scenarios + 1
    end
    local env = new_environment(functions)
    env.parse_cpdlc("/data2/99//N/PROCEED DIRECT TO NERDU", "EDDF", 2)
    env.fmc_atc_uplink(1)
    check(env.atc_proc_dir ~= "", "negative control: stock direct-to interpretation reached")
    scenarios = scenarios + 1
end

local function stock_multi_icao_limit(functions, metar)
    local env = new_environment(functions)
    env.acars_metar_req()
    check(env.HBDR_poll_send_message_packet == "METAR EDDF" and env.receive_msg == 1,
          "stock first METAR request published")
    env.HBDR_poll_send_message_packet = ""
    env.HBDR_poll_message_packet = metar.packet
    env.B738_atc_comm()
    check(env.acars_metar_req_n == 2 and env.receive_msg == 1,
          "known .35 limit: first completion advances index but retains receive_msg")
    for _ = 1, 2 do env.acars_metar_req() end
    check(env.acars_metar_req_send[2] == 0 and env.HBDR_poll_send_message_packet == "",
          "known .35 limit: second ICAO remains gated without external reset/timeout")
    scenarios = scenarios + 1
end

local function main()
    assert(_VERSION == "Lua 5.4", "this offline sidecar requires Lua 5.4")
    assert(#arg == 2, "Usage: lua test_stock_consumer.lua <original-B738.a_fms.lua> <decoder-fixture-file>")
    local source = read_file(arg[1], 6000000)
    check(#source == 5556105 and fnv1a(source) == 0xabc19f23, "unsupported or modified stock .35 source")
    source = source:gsub("\r\n", "\n")
    local functions = {}
    for _, name in ipairs({"parse_cpdlc", "B738_atc_comm", "atc_msg_shift", "acars_msg_shift",
                           "acars_metar_req", "send_metar", "fmc_atc_uplink", "msg_label",
                           "spaces_before", "atc_abort_msgs", "terminate_cpdlc"}) do
        functions[name] = extract(source, name)
    end
    check(functions.parse_cpdlc:find('elseif in_source == 3 then', 1, true) ~= nil, "source-role guard")
    check(functions.B738_atc_comm:find('elseif HBDR_poll_message_type == "info" then', 1, true) ~= nil,
          "original INFO consumer guard")
    local fixtures = read_fixtures(arg[2])
    local metar
    for _, fixture in ipairs(fixtures) do
        run_case(functions, fixture)
        if fixture.name == "metar" then metar = fixture end
    end
    negative_controls(functions)
    stock_multi_icao_limit(functions, assert(metar))
    print(string.format("PASS: stock .35 offline consumer: %d scenarios, %d checks", scenarios, checks))
    print("Provenance: " .. arg[1])
    print("Input pin: 5556105 bytes / FNV-1a abc19f23; original SHA-256 recorded in test header")
    print("Executed original parse_cpdlc, INFO dispatch, message stores, uplink display and METAR gate")
    print("Negative controls: raw LOGOFF and raw direct-to detected; stock multi-ICAO limit retained")
    print("Not proven: full simulator, Lua lifecycle, HTTP/providers, or optional public patch")
end

local ok, failure = xpcall(main, debug.traceback)
if not ok then io.stderr:write(failure .. "\n"); os.exit(1) end
