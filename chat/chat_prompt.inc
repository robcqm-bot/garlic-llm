// The user turn and assistant suffix, shared with the host tokenizer regression.
// The caller supplies encode_into and the template token ids.
static int chat_user_ids(uint32_t* ids, int n, int max, const char* text, int think, int qwen35, int* head) {
    if (n < 0 || n > max - 40) return -1;
    ids[n++] = IM_START;
    n = encode_into(ids, n, max, "user\n");
    // The largest suffix uses 19 byte-level ids; leave room even with a full history prefix.
    n = encode_into(ids, n, max - 32, text);
    ids[n++] = IM_END;
    n = encode_into(ids, n, max, "\n");
    ids[n++] = IM_START;
    n = encode_into(ids, n, max, "assistant\n");
    // Thinking saves state at this frontier, before the opening thought token.
    *head = n;
    if (think) {
        ids[n++] = THINK;
        n = encode_into(ids, n, max, "\n");
    } else if (qwen35) {
        // Qwen3.5's non-thinking template contains an empty thought block.
        ids[n++] = THINK;
        n = encode_into(ids, n, max, "\n\n");
        ids[n++] = THINK_END;
        n = encode_into(ids, n, max, "\n\n");
    }
    return n;
}
