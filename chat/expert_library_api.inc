// ---- Garlic Expert Library & Quantization Budget IPC (Phase 3/4, PR-32): pure CPU, never blocks GPU ----
// Included in main.c (same translation unit: shares its globals, mutexes and helpers).
#define EXPERTS_CATALOG_FILE "/data/garlic_experts.json"
static ExpertCatalog g_experts;
static int g_experts_ready;
static uint32_t g_experts_rejected;

static int experts_load_file_into(ExpertCatalog* dst, const LoraModelInfo* mi, uint64_t budget, int* out_present,
                                      uint32_t* out_loaded, uint32_t* out_rejected) {
    *out_present = 0;
    *out_loaded = 0u;
    *out_rejected = 0u;
    if (expert_catalog_init(dst, mi, budget) != ECAT_OK) return -3;
    size_t n = 0;
    char* txt = (char*)read_all(EXPERTS_CATALOG_FILE, &n);
    if (!txt || !n) {
        free(txt);
        return 0;
    }
    *out_present = 1;
    JNode* pool = malloc(sizeof(JNode) * 2048u);
    if (!pool) {
        free(txt);
        return -2;
    }
    int parse_rc = expert_catalog_load_json(dst, txt, n, pool, 2048, out_loaded, out_rejected);
    free(pool);
    free(txt);
    return parse_rc == ECAT_OK ? 0 : -1;
}

static void experts_config(void) {
    LoraModelInfo mi;
    lora_model_info(&mi);
    uint64_t budget = lora_reg.budget ? (uint64_t)lora_reg.budget
                    : lora_reg.policy_budget ? (uint64_t)lora_reg.policy_budget
                    : ((uint64_t)LORA_DEFAULT_MIB << 20);
    int present = 0;
    uint32_t loaded = 0u, rejected = 0u;
    int rc = experts_load_file_into(&g_experts, &mi, budget, &present, &loaded, &rejected);
    if (rc == -3) {
        say("experts: catalog init failed");
        return;
    }
    g_experts_ready = 1;
    g_experts_rejected = rejected;
    if (!present) {
        say("experts: no %s (empty catalog)", EXPERTS_CATALOG_FILE);
        return;
    }
    if (rc == -1) say("experts: invalid JSON catalog in %s", EXPERTS_CATALOG_FILE);
    say("experts: catalog ready (%u loaded, %u rejected)", (unsigned)loaded, (unsigned)rejected);
}

static void sync_experts_with_lora_locked(void) {
    for (uint32_t i = 0u; i < g_experts.count; i++) {
        ExpertEntry* e = &g_experts.entries[i];
        int res = 0;
        int is_active = 0;
        for (int j = 0; j < lora_reg.n; j++) {
            const LoraEntry* le = &lora_reg.entry[j];
            if ((le->state == LORA_READY || le->state == LORA_ACTIVE) &&
                strcmp(le->manifest.name, e->name) == 0) {
                res = 1;
                if (lora_reg.active == le || le->state == LORA_ACTIVE) is_active = 1;
                break;
            }
        }
        if (res != e->resident || (res && is_active)) {
            expert_catalog_mark_used(&g_experts, e->name, res);
        }
    }
}

void api_experts_json(Sb* out) {
    if (!out) return;
    if (!g_experts_ready) {
        sb_str(out, "{\"error\":\"experts catalog uninitialized\"}");
        return;
    }
    QbConfig qcfg;
    QbPlan qplan;
#ifdef GARLIC_4B
    qb_default_4b(&qcfg);
#else
    qb_default_9b_149(&qcfg);
#endif
    LORA_LOCK();
    sync_experts_with_lora_locked();
    qcfg.lora_arena_bytes = g_experts.arena_budget;
    int qb_rc = qb_plan(&qcfg, &qplan);
    sb_str(out, "{\"catalog\":");
    expert_catalog_json(&g_experts, out);
    char qbuf[320];
    snprintf(qbuf, sizeof(qbuf),
             ",\"rejected_on_load\":%u,\"quant_budget\":{\"status\":\"%s\",\"fits_budget\":%s,"
             "\"direct_limit_mib\":%llu,\"direct_used_mib\":%llu,\"headroom_mib\":%llu,"
             "\"lora_arena_mib\":%llu,\"q3s_layer_count\":%u,\"perf_benchmark_pending\":%s}}",
             (unsigned)g_experts_rejected, qb_status_str(qb_rc), qplan.fits_budget ? "true" : "false",
             (unsigned long long)(qplan.direct_limit_bytes >> 20),
             (unsigned long long)(qplan.direct_used_bytes >> 20),
             (unsigned long long)(qplan.headroom_bytes >> 20),
             (unsigned long long)(qplan.lora_arena_bytes >> 20),
             (unsigned)qplan.q3s_layer_count, qplan.perf_benchmark_pending ? "true" : "false");
    sb_str(out, qbuf);
    LORA_UNLOCK();
}

void api_experts_route(const char* body, size_t body_len, Sb* out, int* http_status) {
    *http_status = 500;
    if (!g_experts_ready) {
        api_json_error(out, "Experts catalog uninitialized.", "server_error", "experts_uninitialized");
        return;
    }
    JNode pool[64];
    int root = json_parse(body ? body : "", body_len, pool, 64);
    if (root < 0 || pool[root].type != J_OBJ) {
        *http_status = 400;
        api_json_error(out, "Route body must be a JSON object.", "invalid_request_error", "invalid_body");
        return;
    }
    char domain[EXPERT_DOMAIN_MAX] = "";
    int dnode = json_get(pool, root, "domain");
    if (dnode >= 0) {
        if (pool[dnode].type != J_STR || pool[dnode].slen == 0u || pool[dnode].slen >= sizeof(domain) ||
            memchr(pool[dnode].s, '\\', pool[dnode].slen) != NULL) {
            *http_status = 400;
            api_json_error(out, "Invalid domain filter.", "invalid_request_error", "invalid_body");
            return;
        }
        memcpy(domain, pool[dnode].s, pool[dnode].slen);
        domain[pool[dnode].slen] = '\0';
    }
    int req_hw = 0;
    int hnode = json_get(pool, root, "require_hw_validated");
    if (hnode >= 0) {
        if (pool[hnode].type == J_BOOL) req_hw = pool[hnode].b ? 1 : 0;
        else if (pool[hnode].type == J_NUM && (pool[hnode].num == 0.0 || pool[hnode].num == 1.0)) req_hw = (int)pool[hnode].num;
        else {
            *http_status = 400;
            api_json_error(out, "Invalid require_hw_validated flag.", "invalid_request_error", "invalid_body");
            return;
        }
    }
    int32_t min_qbps = -1000000;
    int qnode = json_get(pool, root, "min_quality_delta_bps");
    if (qnode >= 0) {
        if (pool[qnode].type != J_NUM || !(pool[qnode].num >= -1000000.0 && pool[qnode].num <= 1000000.0) ||
            (double)(int32_t)pool[qnode].num != pool[qnode].num) {
            *http_status = 400;
            api_json_error(out, "Invalid min_quality_delta_bps.", "invalid_request_error", "invalid_body");
            return;
        }
        min_qbps = (int32_t)pool[qnode].num;
    }
    uint64_t max_arena = 0u;
    int anode = json_get(pool, root, "max_arena_bytes");
    if (anode >= 0) {
        if (pool[anode].type != J_NUM || !(pool[anode].num >= 0.0 && pool[anode].num <= 9007199254740991.0) ||
            (double)(uint64_t)pool[anode].num != pool[anode].num) {
            *http_status = 400;
            api_json_error(out, "Invalid max_arena_bytes.", "invalid_request_error", "invalid_body");
            return;
        }
        max_arena = (uint64_t)pool[anode].num;
    }

    LORA_LOCK();
    sync_experts_with_lora_locked();
    uint32_t best_idx = 0u;
    int sel_rc = expert_catalog_select(&g_experts, domain, req_hw, min_qbps, max_arena, &best_idx);
    if (sel_rc == ECAT_ERR_NOT_FOUND) {
        LORA_UNLOCK();
        *http_status = 404;
        api_json_error(out, "No matching expert satisfies routing constraints.", "invalid_request_error", "expert_not_found");
        return;
    }
    if (sel_rc != ECAT_OK) {
        LORA_UNLOCK();
        *http_status = 400;
        api_json_error(out, "Expert selection failed.", "invalid_request_error", expert_catalog_status_str(sel_rc));
        return;
    }
    const ExpertEntry* best = &g_experts.entries[best_idx];
    uint32_t evict[EXPERT_CATALOG_MAX];
    uint32_t nevict = 0u;
    uint64_t after_bytes = 0u;
    int plan_rc = expert_catalog_plan_swap(&g_experts, best->name, evict, &nevict, &after_bytes);
    if (plan_rc != ECAT_OK) {
        LORA_UNLOCK();
        *http_status = 409;
        api_json_error(out, "Expert exceeds arena budget.", "invalid_request_error", expert_catalog_status_str(plan_rc));
        return;
    }
    sb_str(out, "{\"ok\":true,\"selected\":");
    sb_json_str(out, best->name, strlen(best->name));
    sb_str(out, ",\"domain\":");
    sb_json_str(out, best->domain, strlen(best->domain));
    sb_str(out, ",\"already_resident\":");
    sb_str(out, best->resident ? "true" : "false");
    sb_str(out, ",\"arena_bytes\":");
    sb_int(out, (long long)best->arena_bytes);
    sb_str(out, ",\"quality_delta_bps\":");
    sb_int(out, (long long)best->quality_delta_bps);
    sb_str(out, ",\"hw_validated\":");
    sb_str(out, best->hw_validated ? "true" : "false");
    sb_str(out, ",\"evict\":[");
    for (uint32_t i = 0u; i < nevict; i++) {
        const char* ename = g_experts.entries[evict[i]].name;
        if (i > 0u) sb_str(out, ",");
        sb_json_str(out, ename, strlen(ename));
    }
    sb_str(out, "],\"resident_after_bytes\":");
    sb_int(out, (long long)after_bytes);
    sb_str(out, "}");
    LORA_UNLOCK();
    *http_status = 200;
}

void api_experts_reload(Sb* out, int* http_status) {
    *http_status = 500;
    if (!out) return;
    ExpertCatalog* next_cat = calloc(1, sizeof(*next_cat));
    if (!next_cat) {
        api_json_error(out, "Out of memory.", "server_error", "out_of_memory");
        return;
    }
    LoraModelInfo mi;
    lora_model_info(&mi);
    LORA_LOCK();
    uint64_t budget = lora_reg.budget ? (uint64_t)lora_reg.budget
                    : lora_reg.policy_budget ? (uint64_t)lora_reg.policy_budget
                    : ((uint64_t)LORA_DEFAULT_MIB << 20);
    LORA_UNLOCK();
    int present = 0;
    uint32_t loaded = 0u, rejected = 0u;
    int rc = experts_load_file_into(next_cat, &mi, budget, &present, &loaded, &rejected);
    if (rc == -2 || rc == -3) {
        free(next_cat);
        api_json_error(out, rc == -2 ? "Out of memory." : "Experts catalog init failed.", "server_error",
                       rc == -2 ? "out_of_memory" : "experts_init_failed");
        return;
    }
    if (rc == -1) {
        free(next_cat);
        *http_status = 400;
        api_json_error(out, "Invalid JSON in /data/garlic_experts.json; previous catalog preserved.",
                       "invalid_request_error", "invalid_experts_catalog");
        return;
    }
    LORA_LOCK();
    g_experts = *next_cat;
    free(next_cat);
    g_experts_rejected = rejected;
    g_experts_ready = 1;
    sync_experts_with_lora_locked();
    char hdr[192];
    snprintf(hdr, sizeof(hdr),
             "{\"ok\":true,\"source\":\"%s\",\"file_present\":%s,\"loaded\":%u,\"rejected\":%u,\"catalog\":",
             EXPERTS_CATALOG_FILE, present ? "true" : "false", (unsigned)loaded, (unsigned)rejected);
    sb_str(out, hdr);
    expert_catalog_json(&g_experts, out);
    sb_str(out, "}");
    LORA_UNLOCK();
    *http_status = 200;
}

static int api_lora_spec_default_enabled(void) {
    size_t n = 0;
    char* txt = (char*)read_all("/data/garlic_lora_spec.txt", &n);
    int off = txt && n > 0 && txt[0] == '0';
    free(txt);
    return !off;
}

#define API_FILTER_TOOLS(calls, nc, denied_ptr) fw_filter_tool_calls(&firewall, "api", (calls), (nc), (denied_ptr))
#include "api_run.inc"   // the OpenAI-compatible API's jobs on the model (api.c serves the requests)

static void kv_fs_probe_config(void) {
    FILE* flag = fopen("/data/garlic_kv_fs_probe.txt", "rb");
    int enabled, mode, read_error, close_error;
    KvFsPosix ctx;
    KvFsProbeOps ops;
    KvFsProbeReport report;
    char json[512];
    if (!flag) return;
    // exact opt-in, before GPU/device work; never probe the live KV namespace.
    mode = fgetc(flag);
    enabled = (mode == '1' || mode == '2') && fgetc(flag) == EOF;
    read_error = ferror(flag);
    close_error = fclose(flag);
    if (!enabled || read_error || close_error) {
        say("kv fs probe: invalid/unreadable opt-in; skipped");
        return;
    }
    if (kv_fs_posix_init(&ctx, "/data/garlic-kv-fs-probe", &ops)) return;
    kv_fs_probe_run(&ops, &report);
    if (kv_fs_probe_json(&report, json, sizeof(json)) >= 0)
        say("kv fs probe: %s", json);
    if (mode == '2' && report.io_passed) {
        KvFsObserverReport control, observation;
        char observation_json[768];
        kv_fs_observer_run("/data/garlic-kv-fs-observer-control", 2, 1, &control);
        if (kv_fs_observer_json(&control, observation_json, sizeof(observation_json)) >= 0)
            say("kv fs observation control: %s", observation_json);
        // A reader that did not detect the deliberately missing pointer cannot
        // support a passing observation of the real replacement operation.
        if (!control.error_code && !control.cleanup_error && control.missing && control.replacements == 2) {
            kv_fs_observer_run("/data/garlic-kv-fs-observer", KV_FS_OBSERVER_ROUNDS, 0, &observation);
            if (kv_fs_observer_json(&observation, observation_json, sizeof(observation_json)) >= 0)
                say("kv fs observation: %s", observation_json);
        }
    }
}

static void kv_fs_recovery_config(void) {
    FILE* flag=fopen("/data/garlic_kv_recovery.txt","rb");
    char bytes[36],id[33],json[768];KvFsRecoveryReport report;
    if (!flag) return;
    size_t size=fread(bytes,1,sizeof(bytes),flag);
    int bad=ferror(flag),closed=fclose(flag);
    // P/V + 32 lower-case hex digits + boundary 1..4 + schema byte 1.
    // A single boundary per boot avoids later probe writes washing it out.
    if (size!=35 || bad || closed || (bytes[0]!='P' && bytes[0]!='V') ||
        bytes[33]<'1' || bytes[33]>'4' || bytes[34]!='1') {
        say("kv fs recovery: skipped invalid opt-in");return;
    }
    memcpy(id,bytes+1,32);id[32]=0;
    if (!kv_fs_recovery_id(id)) { say("kv fs recovery: skipped invalid run id");return; }
    kv_fs_recovery_native("/data",id,(unsigned)(bytes[33]-'0'),bytes[0]=='V',&report);
    if (kv_fs_recovery_json(&report,json,sizeof(json))>=0) say("kv fs recovery: %s",json);
}

// Enable Newlib/FreeBSD libc malloc/FILE spin locks before spawning scePthreadCreate threads.
extern struct { int can_do_threads, threaded, secure; volatile int threads_minus_1; } __libc;

int main(void) {
    __libc.threads_minus_1 = 1;
    if (rename(LOG_FILE, LOG_PREV)) unlink(LOG_FILE);   // the last log of this app is kept, as LOG_PREV
    say("starting");
#ifdef GARLIC_EXPERIMENTAL_LOOP
    say("EXPERIMENTAL BUILD: GARLIC_EXPERIMENTAL_LOOP (P3-13, layers in a loop): not a normal version, do not publish");
#endif
    boot_report();
    kv_fs_probe_config();
    kv_fs_recovery_config();
    scePthreadMutexInit(&tel_mu, NULL, "garlic_tel");
    telemetry_set_clock(&api_tel, now);   // (now(): the TSC in seconds, the same clock the requests are timed with)
    telemetry_set_lock(&api_tel, tel_lock, tel_unlock, NULL);
    fw_config();
    sidecar_config();
#ifdef GARLIC_EXPERIMENTAL_SOFA
    sofa_config();
#endif
    sched_config();
    aud_config();
    mem_config();
#ifdef GARLIC_EXPERIMENTAL_WORM
    worm_config();
#endif
    thermal_config();
    tool_config();
    ds4_config();
    router_config();
#ifdef GARLIC_EXPERIMENTAL_TIME_TRAVEL
    tt_config();
#endif
#ifdef GARLIC_EXPERIMENTAL_DUPLEX
    duplex_config();
#endif
#ifdef GARLIC_EXPERIMENTAL_MOE
    moe_config();
#endif
#ifdef GARLIC_EXPERIMENTAL_CLUSTER
    cluster_config();
#endif
#ifdef GARLIC_EXPERIMENTAL_GAME_GEN
    ggen_config();
#endif
#ifdef GARLIC_EXPERIMENTAL_GAMEPLAY
    gidx_config();
#endif
    drag_config();
    kv_config();
    sceSysmoduleLoadModule(ORBIS_SYSMODULE_IME_DIALOG);
    sceCommonDialogInitialize();
    int user_init_rc=sceUserServiceInitialize(NULL);
    user_id=-1;
    int user_initial_rc=sceUserServiceGetInitialUser(&user_id);
    int user_foreground_rc=0, user_list_rc=0;
    if(user_initial_rc || user_id<=0 || user_id==255) {
        user_id=-1;
        user_foreground_rc=sceUserServiceGetForegroundUser(&user_id);
        if(user_foreground_rc || user_id<=0 || user_id==255) {
            OrbisUserServiceLoginUserIdList users={{-1,-1,-1,-1}};
            user_list_rc=sceUserServiceGetLoginUserIdList(&users);
            int unique=-1, count=0;
            if(!user_list_rc) for(int i=0;i<4;i++) {
                int candidate=users.userId[i];
                if(candidate>0 && candidate!=255 && candidate!=unique) {unique=candidate;count++;}
            }
            user_id=count==1?unique:-1;
        }
    }
    say("user service: init 0x%x initial 0x%x foreground 0x%x list 0x%x selected %d",
        user_init_rc,user_initial_rc,user_foreground_rc,user_list_rc,user_id);
    if(user_id<=0 || user_id==255) {
        // A remotely launched app can lack a user context. Do not trap the owner
        // in a fatal screen with no usable controller or initialize devices as -1.
        say("fatal: no valid active user; returning before device/GPU initialization");
        return 1;
    }
    input_usb_init(user_id);
    native_ready=1;
    scePadInit();
    g_pad = scePadOpen(user_id, 0, 0, NULL);
    int lang = 1;
    sceSystemServiceParamGetInt(ORBIS_SYSTEM_SERVICE_PARAM_ID_LANG, &lang);
    ui_lang = lang_from_system(lang);
    say("user %d, pad %d, system language %d -> ui %d", user_id, g_pad, lang, ui_lang);
    int vr = video_init();
    if (vr) {
        say("video init failed: %d", vr);
        for (;;) sceKernelUsleep(1000000);
    }
    if (ui_init(ASSETS)) {
        say("ui assets missing: %s", ui_error);
        for (;;) sceKernelUsleep(1000000);
    }
    sceSystemServiceHideSplashScreen();   // the system shows pic1.png until the app says it is drawing
    say("video and fonts ready");
    loading((void*)tr(S_PREPARING), 0.0f, NULL);
    size_t tsize;
    uint8_t* tdata = read_all(ASSETS "/tokenizer.bin", &tsize);
    if (!tdata || tok_load(&tok, tdata, tsize)) show_error("tokenizer.bin");
    say("tokenizer: %u tokens", tok.n_vocab);
    eng_margin_mb = 64 - ui_screen_pool_mb();   // (the screen block came out of the system's 64 MiB)
    const char* eng_assets = ASSETS;
    if (engine_init(&eng, eng_assets, loading, (void*)tr(S_LOADING_MODEL))) show_error(eng.error);
    say("language model ready; GPU memory used %u of %u MiB; context cache %s, %u tokens (%u while voice mode "
        "borrows %u MiB)", (unsigned)(eng.next >> 20), (unsigned)(eng.mem_size >> 20),
        eng.tq ? "TurboQuant 4-bit" : "fp16 k + int8 v", eng.max_seq, eng.lend_ctx, (unsigned)(eng.kv_split >> 20));
    if (t3_init(&eng, ASSETS) == 0) {   // text to speech, first half (Chatterbox T3)
        say("T3 ready; GPU memory used %u of %u MiB", (unsigned)(eng.next >> 20), (unsigned)(eng.mem_size >> 20));
    } else {
        say("T3 not loaded: %s", eng.error);
    }
    if (eng.gpu_pending) show_error(eng.error);   // (belt: t3_init reports an unresolved tune itself now -- the flag
                                                  //  here means it was set elsewhere; no further engine work runs)
    loading((void*)tr(S_LOADING_VOICE), 0.99f, NULL);
    if (asr_init(&eng, ASSETS) == 0)
        say("speech to text ready: up to %u s of audio", eng.asr.max_frames * 8 / 100);
    else
        say("speech to text not available (missing or no GPU memory left)");
    if (eng.gpu_pending) show_error(eng.error);   // (as before: the inits are optional, an unresolved submission is not)
    size_t flex0 = 0;   // system memory left (the 9B's dictation weights live there; Python borrows them)
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex0);
    say("GPU memory used: %u of %u MiB; system RAM free: %u MiB", (unsigned)(eng.next >> 20),
        (unsigned)(eng.mem_size >> 20), (unsigned)(flex0 >> 20));
#ifdef GARLIC_SPEC
    if (spec_init(&eng, eng_assets) == 0) spec_lend();   // (before the start-up tests: they use it)
    else say("spec: no MTP head (mtp.idx, the q4s model or a kernel missing)");
#endif
    lora_config();   // (outside GARLIC_SPEC: the 4B stages adapters too, and after every Garlic consumer)
    experts_config();
    kv_split_test();
    tts_boot();
    size_t flex1 = 0;
    ((int32_t(*)(size_t*))sceKernelAvailableFlexibleMemorySize)(&flex1);
    say("voice %s; system RAM free: %u MiB", tts_ready ? "ready" : "not available", (unsigned)(flex1 >> 20));
    view.temperature = 0.7f;
    think_config();
    api_set_model(MODEL_NAME);
    api_config();   // the OpenAI-compatible API (api.h), if it was left on; its jobs run in the loop below

    uint32_t prev = 0;
    int scroll_held = 0;
    for (;;) {
        ApiJob* api_job_now = !generating && !in_voice_mode ? api_take() : NULL;
        if (api_job_now) {   // an API request: the model answers it now, the chat waits
            api_job(api_job_now);
            api_done(api_job_now);
            prev = read_buttons();   // (a button still held from the wait is not a new press)
        }
        uint32_t buttons = read_buttons();
        uint32_t pressed = buttons & ~prev;
        prev = buttons;
        static char native_text[2048];
        native_text[0]=0;
        if(!generating) {
            for(unsigned i=0;i<native_frame.n;i++) {
                char text[5];
                input_usb_set_layout(kb.layout);
            if(input_usb_text(&native_frame.keys[i],text)) kb_append(native_text,sizeof(native_text),text);
            }
            // Footer geometry belongs to the last frame; main owns drawing only while not generating.
            if(native_frame.left_pressed) {
                int hit=ui_footer_hit(native_frame.x,native_frame.y);
                if(hit==BTN_CROSS) pressed|=ORBIS_PAD_BUTTON_CROSS;
                if(hit==BTN_TRIANGLE) pressed|=ORBIS_PAD_BUTTON_TRIANGLE;
                if(hit==BTN_R3) pressed|=ORBIS_PAD_BUTTON_R3;
            }
        }
        if(native_frame.wheel) {
            int scroll=view.scroll+native_frame.wheel*80;
            view.scroll=scroll>0?scroll:0;
        }
        if (generating) {
            if (pressed & ORBIS_PAD_BUTTON_CIRCLE) finish_turn(0);
            else generate_one();
        } else if (pressed&PAD_KEYBOARD_HELP) {
            keyboard_controls();prev=read_buttons();
        } else if (native_text[0] || (pressed & (ORBIS_PAD_BUTTON_CROSS | ORBIS_PAD_BUTTON_OPTIONS))) {
            static char text[2048];
            int cross = (pressed & ORBIS_PAD_BUTTON_CROSS) != 0;
            int accepted;
            if(native_text[0]) {
                snprintf(text,sizeof(text),"%s",native_text);
                accepted=keyboard(text,1500,1);
            } else accepted=cross?keyboard(text,1500,0):ask_user(text,sizeof(text));
            if (accepted) {
                say("user wrote %d bytes", (int)strlen(text));
                start_turn(text);
            }
            prev = read_buttons();
        } else if (pressed & ORBIS_PAD_BUTTON_L1) {
            voice_mode();
            prev = read_buttons();
        } else if ((pressed & ORBIS_PAD_BUTTON_R1) && code_msg() >= 0) {
            run_python();
            prev = read_buttons();
        } else if (pressed & ORBIS_PAD_BUTTON_SQUARE) {
            push_to_talk();
            prev = read_buttons();
        } else if (pressed & ORBIS_PAD_BUTTON_TRIANGLE) {
            msgs_clear();
            pos = 0;
            need_close = 0;
            view.scroll = 0;
        }
        else if (pressed & (ORBIS_PAD_BUTTON_R3 | ORBIS_PAD_BUTTON_TOUCH_PAD)) think_toggle();
        else if ((pressed & ORBIS_PAD_BUTTON_L3) && !(buttons & PAD_DIRS)) api_toggle();   // (not while scrolling)
        if (!generating && !(buttons & (ORBIS_PAD_BUTTON_UP | ORBIS_PAD_BUTTON_DOWN))) hist_ahead(8);
        if (!generating && inj_ask_ready) {   // (test aid: "ask" in /data/garlic_keys.txt)
            say("user wrote %d bytes (test file)", (int)strlen(inj_ask));
            start_turn(inj_ask);
            inj_ask_ready = 0;
        }
        if (pressed & ORBIS_PAD_BUTTON_L2) view.temperature = view.temperature > 0.05f ? view.temperature - 0.1f : 0.0f;
        if (pressed & ORBIS_PAD_BUTTON_R2) view.temperature = view.temperature < 1.45f ? view.temperature + 0.1f : 1.5f;
        int up = (buttons & ORBIS_PAD_BUTTON_UP) != 0, down = (buttons & ORBIS_PAD_BUTTON_DOWN) != 0;
        scroll_held = up || down ? scroll_held + 1 : 0;
        int step = 14 + (scroll_held > 40 ? 40 : scroll_held);   // speeds up while held
        if (up) view.scroll += step;
        if (down) view.scroll = view.scroll > step ? view.scroll - step : 0;
        show_chat();
    }
}
