// For the tests that include hle_nvn.c: the host's import table without the loader (host/hle/hle.c resolve_import). A name without a row: 0
#pragma once
uint64_t resolve_import(module_t *m, const char *name, int weak) {
    (void)m; (void)weak; unsigned long n; const hle_ent *e = (const hle_ent *)DM_TABLE_GET(swhle, &n);
    for (unsigned long i = 0; i < n / sizeof *e; i++) if (!strcmp(e[i].name, name)) return (uint64_t)dm_hwrap(e[i].fn);
    return 0;
}
