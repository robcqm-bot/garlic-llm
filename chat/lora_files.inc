// stages the /data pair of one adapter (the start-up scan and the activate job share this): reads both files,
// checks their sizes, parses and validates the manifest, hashes the weights. NULL with lora_reg.error on any
// refusal -- nothing becomes resident.
static const LoraEntry* lora_stage_pair(const char* name) {
    if (!lora_name_ok(name)) {
        snprintf(lora_reg.error, sizeof(lora_reg.error), "%s", "invalid adapter name");
        return NULL;
    }
    char json_path[300], bin_path[300];
    snprintf(json_path, sizeof(json_path), "/data/%s.lora.json", name);
    snprintf(bin_path, sizeof(bin_path), "/data/%s.lora.bin", name);
    struct stat js, bs;
    if (stat(json_path, &js) || stat(bin_path, &bs) || js.st_size <= 0 || js.st_size > 65536 || bs.st_size <= 0 ||
        bs.st_size > LORA_MAX_BIN) {
        snprintf(lora_reg.error, sizeof(lora_reg.error), "%s",
                 "the .lora.json/.lora.bin pair is missing or over-sized");
        return NULL;
    }
    size_t jn = 0, bn = 0;
    char* json = (char*)read_all(json_path, &jn);
    uint8_t* bin = (uint8_t*)read_all(bin_path, &bn);
    JNode* pool = malloc(sizeof(JNode) * API_MAX_NODES);
    LoraModelInfo mi;
    lora_model_info(&mi);
    const char* missing = !json ? "the manifest did not read"
                          : !bin ? "the .bin did not read"
                          : !pool ? "no memory for the parse pool"
                                  : NULL;
    const LoraEntry* e = missing ? NULL : lora_stage(&lora_reg, &mi, name, json, jn, pool, API_MAX_NODES, bin, bn);
    if (missing) snprintf(lora_reg.error, sizeof(lora_reg.error), "%s", missing);
    free(pool);
    free(json);
    free(bin);
    return e;
}
