// A made-up game for the finder: the same shapes as the real thing (native handlers with their guard and id, an
// ownership table, functions that use it, callbacks registered by address). Linked at the known build's layout.
typedef unsigned int u32; typedef unsigned long long u64; typedef unsigned short u16; typedef unsigned char u8;
typedef struct { u32 key, state, cap, size; u32* owners; u32 pad[4]; u32 home, guid[4]; u8 active, tail[3]; } Row;
_Static_assert(sizeof(Row) == 64, "row");
struct { Row* rows; u16 count, cap; } g_table __attribute__((section(".data.table")));
u32 g_events __attribute__((section(".data.other")));
void (*g_added)(u32, u32) __attribute__((section(".data.other")));
void (*g_removed)(u32, u32) __attribute__((section(".data.other")));
#define NI __attribute__((noinline, used))
NI void publish(u32 what, u32 who) { g_events = g_events * 31 + what + who; }
NI u32* grow(Row* r) { g_events += r->cap; return r->owners + 1; }
NI void add_owner(u32 who, u32 property) {
    for (u16 i = 0; i < g_table.count; ++i) {
        Row* r = &g_table.rows[i];
        if (r->key != property) continue;
        for (u32 k = 0; k < r->size; ++k) if (r->owners[k] == who) return;
        if (r->size == r->cap) r->owners = grow(r);
        r->owners[r->size++] = who; publish(1, who); return;
    }
}
NI void remove_owner(u32 who, u32 property) {
    for (u16 i = 0; i < g_table.count; ++i) {
        Row* r = &g_table.rows[i];
        if (r->key != property) continue;
        for (u32 k = 0; k < r->size; ++k) if (r->owners[k] == who) { r->owners[k] = r->owners[--r->size]; publish(2, who); return; }
    }
}
NI void set_active(u32 property, u8 on) {
    for (u16 i = 0; i < g_table.count; ++i) if (g_table.rows[i].key == property) { g_table.rows[i].active = on; publish(3, on); return; }
}
void (*g_activeTable[2])(u32, u8) __attribute__((section(".data.other"), used)) = {0, set_active};
NI u32 owned_estates(void) { u32 n = 0; for (u16 i = 0; i < g_table.count; ++i) n += g_table.rows[i].active; return n; }
NI u32 estate_lots(u32 h) { return h * 3 + g_events; }
NI void register_callbacks(void) { g_added = add_owner; g_removed = remove_owner; }
NI void unrelated(void) { publish(9, 9); }
#define HANDLER(name, sec, id, fn) __asm__(".section " sec ",\"ax\",@progbits\n.p2align 4\n.globl " name "\n" name ":\n" \
    "push %rbp\nmov %rsp,%rbp\npush %rbx\npush %rax\ncmpl $0,0x10(%rdi)\njs 1f\nmov %rdi,%rbx\ncall " fn "\nmov 8(%rbx),%rcx\nmov %eax,(%rcx)\nadd $8,%rsp\npop %rbx\npop %rbp\nret\n" \
    "1: movabs $" id ",%rax\nmov %rax,(%rdi)\nadd $8,%rsp\npop %rbx\npop %rbp\nret\n.text\n");
HANDLER("nat_owned", ".nat.owned", "0x7D0EAC92549AC8DD", "owned_estates")
HANDLER("nat_lots", ".nat.lots", "0xD87F2B4C6BC8E907", "estate_lots")
