// ---- Hysteresis Thermal Governor (P1-04): CPU-only, under thermal_mu ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
static OrbisPthreadMutex thermal_mu;
static ThermalGov thermal_gov;
static int thermal_ready;

// Observation phase (Experiment B): the console sensor feeds the governor, but nothing consumes its state yet.
// Prototypes as the homebrew uses them (the toolchain headers do not declare them); the unit (assumed whole
// Celsius) and the sensor index are validated on the console, see thermal_sensor.h.
int sceKernelGetCpuTemperature(int* celsius);
int sceKernelGetSocSensorTemperature(int sensor, int* celsius);
static ThermalSensorStats thermal_sensor;   // under thermal_mu

static void* thermal_sensor_main(void* arg) {
    (void)arg;
    for (;;) {
        int c = 0, soc = 0;
        int rc = sceKernelGetCpuTemperature(&c);
        int soc_rc = sceKernelGetSocSensorTemperature(0, &soc);
        ThermalSample s;
        thermal_sensor_to_sample(rc, c, sofa_now_ms(), &s);
        scePthreadMutexLock(&thermal_mu);
        ThermalState before = thermal_gov.state;
        if (thermal_sensor_should_feed(&thermal_sensor, &s)) {
            ThermalDecision dec;
            memset(&dec, 0, sizeof(dec));
            thermal_gov_update(&thermal_gov, &s, &dec);
        }
        thermal_sensor_record(&thermal_sensor, rc, c, &s, soc_rc, soc);
        ThermalState after = thermal_gov.state;
        int stop_now = thermal_sensor_should_stop(&thermal_sensor);
        if (stop_now) thermal_sensor.stopped = 1;
        int do_log = thermal_sensor_should_log(&thermal_sensor, after != before);
        uint64_t n = thermal_sensor.samples, errs = thermal_sensor.errors;
        uint32_t gerr = thermal_gov.consecutive_sensor_errors;
        scePthreadMutexUnlock(&thermal_mu);
        if (stop_now) {
            say("thermal: sensor unavailable from sandbox after %llu samples (last_rc=0x%x); stopping poll thread, manual POST /v1/thermal stays active",
                (unsigned long long)n, (unsigned)rc);
            break;
        }
        if (do_log)
            say("thermal: state=%s cpu_rc=%d cpu=%d soc_rc=%d soc=%d samples=%llu errors=%llu gov_errs=%u",
                thermal_state_str(after), rc, c, soc_rc, soc, (unsigned long long)n, (unsigned long long)errs, (unsigned)gerr);
        sceKernelUsleep(THERMAL_SENSOR_PERIOD_MS * 1000);
    }
    return NULL;
}

static void thermal_config(void) {
    if (scePthreadMutexInit(&thermal_mu, NULL, "garlic_therm")) return;
    ThermalGovConfig cfg = {
        .temp_preventive_mc = 72000,
        .temp_protect_mc = 82000,
        .hysteresis_mc = 3000,
        .min_hold_ms = 5000u,
        .max_sensor_errors = 3u,
        .normal_max_k = 2u,
        .preventive_max_k = 1u,
    };
    if (thermal_gov_init(&thermal_gov, &cfg) == THERMAL_OK) {
        thermal_ready = 1;
        say("thermal_gov: initialized (prev=%d mC, prot=%d mC)",
            (int)cfg.temp_preventive_mc, (int)cfg.temp_protect_mc);
    }
    if (!thermal_ready) return;
    OrbisPthreadAttr attr;
    OrbisPthread th;
    scePthreadAttrInit(&attr);
    scePthreadAttrSetstacksize(&attr, 64 << 10);
    if (scePthreadCreate(&th, &attr, thermal_sensor_main, NULL, "garlic_therm_s"))
        say("thermal: no sensor thread (POST /v1/thermal still works)");
}

void api_thermal_status(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!thermal_ready) {
        *http_status = 503;
        api_json_error(out, "Thermal governor unavailable.", "server_error", "thermal_unavailable");
        return;
    }
    scePthreadMutexLock(&thermal_mu);
    ThermalState st = thermal_gov.state;
    int has_s = thermal_gov.has_sample;
    uint32_t trans = thermal_gov.transitions;
    uint32_t errs = thermal_gov.consecutive_sensor_errors;
    ThermalGovConfig cfg = thermal_gov.cfg;
    ThermalSensorStats ss = thermal_sensor;
    scePthreadMutexUnlock(&thermal_mu);

    const char* sname = thermal_state_str(st);
    sb_str(out, "{\"ok\":true,\"initialized\":true,\"mode\":\"observe\",\"source\":");
    sb_str(out, ss.has_ok ? "\"sensor\"" : "\"manual\"");
    sb_str(out, ",\"state\":");
    sb_json_str(out, sname, strlen(sname));
    sb_str(out, ",\"has_sample\":");
    sb_str(out, has_s ? "true" : "false");
    sb_str(out, ",\"transitions\":");
    sb_int(out, (long long)trans);
    sb_str(out, ",\"consecutive_sensor_errors\":");
    sb_int(out, (long long)errs);
    sb_str(out, ",\"cfg\":{\"temp_preventive_mc\":");
    sb_int(out, (long long)cfg.temp_preventive_mc);
    sb_str(out, ",\"temp_protect_mc\":");
    sb_int(out, (long long)cfg.temp_protect_mc);
    sb_str(out, ",\"hysteresis_mc\":");
    sb_int(out, (long long)cfg.hysteresis_mc);
    sb_str(out, ",\"min_hold_ms\":");
    sb_int(out, (long long)cfg.min_hold_ms);
    // Sensor block: counters always; temperatures are 0 until a valid reading exists (soc_temp_mc 0 = SoC not valid).
    sb_str(out, "},\"sensor\":{\"samples\":");
    sb_int(out, (long long)ss.samples);
    sb_str(out, ",\"errors\":");
    sb_int(out, (long long)ss.errors);
    sb_str(out, ",\"last_rc\":");
    sb_int(out, (long long)ss.last_rc);
    sb_str(out, ",\"last_raw\":");   // the API's raw value, kept even when rejected: shows the real unit
    sb_int(out, (long long)ss.last_c);
    sb_str(out, ",\"last_temp_mc\":");
    sb_int(out, (long long)ss.last_mc);
    sb_str(out, ",\"min_temp_mc\":");
    sb_int(out, (long long)ss.min_mc);
    sb_str(out, ",\"max_temp_mc\":");
    sb_int(out, (long long)ss.max_mc);
    sb_str(out, ",\"soc_ok\":");
    sb_str(out, ss.soc_ok ? "true" : "false");
    sb_str(out, ",\"soc_temp_mc\":");
    sb_int(out, (long long)ss.soc_c * 1000);
    sb_str(out, ",\"last_sample_ms\":");
    sb_int(out, (long long)ss.last_ms);
    sb_str(out, ",\"period_ms\":");
    sb_int(out, THERMAL_SENSOR_PERIOD_MS);
    sb_str(out, ",\"stopped\":");
    sb_str(out, ss.stopped ? "true" : "false");
    sb_str(out, "}}");
    if (!out->oom) *http_status = 200;
}

void api_thermal_action(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    if (!thermal_ready) {
        *http_status = 503;
        api_json_error(out, "Thermal governor unavailable.", "server_error", "thermal_unavailable");
        return;
    }
    scePthreadMutexLock(&thermal_mu);
    int sensor_active = thermal_sensor.has_ok;
    scePthreadMutexUnlock(&thermal_mu);
    if (sensor_active) {
        *http_status = 409;
        api_json_error(out, "Thermal samples come from the console sensor.", "invalid_request_error", "thermal_sensor_active");
        return;
    }
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    if (!pool) { out->oom = 1; return; }
    int root = json_parse(body ? body : "", body_len, pool, API_MAX_NODES);
    if (root < 0 || pool[root].type != J_OBJ) {
        free(pool);
        *http_status = 400;
        api_json_error(out, "Thermal body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char action[24] = "update";
    int n_act = json_get(pool, root, "action");
    if (n_act >= 0) sofa_jstr(pool, n_act, action, sizeof(action));
    int n_ok = json_get(pool, root, "sensor_ok");
    int n_temp = json_get(pool, root, "temp_mc");
    int n_hw = json_get(pool, root, "hw_throttle_flag");
    int n_tps = json_get(pool, root, "tok_per_s");
    int n_p95 = json_get(pool, root, "p95_inter_token_ms");
    int sensor_ok = (n_ok >= 0 && pool[n_ok].type == J_BOOL) ? pool[n_ok].b : 1;
    int32_t temp_mc = (n_temp >= 0 && pool[n_temp].type == J_NUM) ? (int32_t)pool[n_temp].num : 55000;
    uint8_t hw_flag = (n_hw >= 0 && pool[n_hw].type == J_BOOL) ? (uint8_t)(pool[n_hw].b ? 1u : 0u) : 0u;
    double tps = (n_tps >= 0 && pool[n_tps].type == J_NUM && pool[n_tps].num >= 0.0) ? pool[n_tps].num : 0.0;
    double p95 = (n_p95 >= 0 && pool[n_p95].type == J_NUM && pool[n_p95].num >= 0.0) ? pool[n_p95].num : 0.0;
    free(pool);

    if (strcmp(action, "update") != 0) {
        *http_status = 400;
        api_json_error(out, "Unsupported thermal action (expected 'update').", "invalid_request_error", "invalid_body");
        return;
    }

    ThermalSample sample = {
        .sensor_ok = sensor_ok,
        .temp_mc = temp_mc,
        .now_ms = sofa_now_ms(),
        .hw_throttle_flag = hw_flag,
        .tok_per_s = tps,
        .p95_inter_token_ms = p95,
    };
    ThermalDecision dec;
    memset(&dec, 0, sizeof(dec));
    scePthreadMutexLock(&thermal_mu);
    int rc = thermal_gov_update(&thermal_gov, &sample, &dec);
    scePthreadMutexUnlock(&thermal_mu);

    if (rc != THERMAL_OK) {
        *http_status = 400;
        api_json_error(out, "Thermal sample rejected.", "invalid_request_error", "thermal_rejected");
        return;
    }
    const char* sname = thermal_state_str(dec.state);
    *http_status = 200;
    sb_str(out, "{\"ok\":true,\"action\":\"update\",\"state\":");
    sb_json_str(out, sname, strlen(sname));
    sb_str(out, ",\"allow_background\":");
    sb_str(out, dec.allow_background ? "true" : "false");
    sb_str(out, ",\"pause_non_critical\":");
    sb_str(out, dec.pause_non_critical ? "true" : "false");
    sb_str(out, ",\"throttle_generation\":");
    sb_int(out, (long long)dec.throttle_generation);
    sb_str(out, ",\"max_spec_k\":");
    sb_int(out, (long long)dec.max_spec_k);
    sb_str(out, ",\"transitions\":");
    sb_int(out, (long long)dec.transitions);
    sb_str(out, ",\"consecutive_sensor_errors\":");
    sb_int(out, (long long)dec.consecutive_sensor_errors);
    sb_str(out, "}");
}

