"""Fixed real-model coding prompts; tests are kept out of model requests."""

TASKS = [
    {
        "id": "c-parse-i32", "language": "c",
        "prompt": "Write C99 code only, no markdown, for int parse_i32(const char *s, int *out). Assume 32-bit int and valid non-NULL pointers. Accept exactly an optional ASCII + or - followed by one or more ASCII decimal digits, and nothing else. Reject empty input, whitespace, sign only, junk and values outside [-2147483648,2147483647]. Return 1 and set *out on success; return 0 and leave *out unchanged on failure. Avoid signed overflow and undefined behavior. Include needed standard headers, no main, no I/O, no allocation. O(n) time, O(1) space.",
    },
    {
        "id": "sql-customer-leaders", "language": "sql",
        "prompt": "Write one SQLite SELECT query only, no markdown. Tables: customers(id INTEGER PRIMARY KEY, region TEXT NOT NULL); orders(id INTEGER PRIMARY KEY, customer_id INTEGER NOT NULL, amount INTEGER NOT NULL, status TEXT NOT NULL). Return region, customer_id, total for ALL customers tied for the largest sum of paid order amounts within each region. Customers with no paid orders have total 0. Negative paid amounts are allowed. Ignore all other statuses. Include regions with no orders. Sort by region ascending then customer_id ascending. Do not create/modify tables. You may use CTEs and window functions. Do not use arbitrary tie-breaking.",
    },
    {
        "id": "python-lru-repair", "language": "python",
        "prompt": "Repair this Python LRU cache and return only the complete corrected class LRU, no markdown or tests. Requirements: capacity is a nonnegative integer; get(key) returns stored integer value or -1 when missing and promotes a hit to most recent; put(key,value) inserts/updates and promotes, evicting the least recently used key only when necessary. Capacity 0 stores nothing. Values include 0 and -1. Average O(1) get/put. Use collections.OrderedDict, no other imports or I/O. Buggy code:\nfrom collections import OrderedDict\nclass LRU:\n def __init__(self, capacity): self.cap=capacity; self.d=OrderedDict()\n def get(self, key):\n  if self.d.get(key): return self.d[key]\n  return -1\n def put(self,key,value):\n  if len(self.d)>=self.cap: self.d.popitem(last=False)\n  self.d[key]=value",
    },
]
