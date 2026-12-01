#include "mods.h"
#include "../../runtime/src/modassets.h"
#include "platform.h"
#include <algorithm>
#include <cstring>

namespace launcher {

static void add_problem(const char *msg, void *ud) { static_cast<ModList *>(ud)->problems.push_back(msg); }

static void add_check(int kind, const char *name, void *ud) {
    ModCheck &c = *static_cast<ModCheck *>(ud);
    (kind == MODCHECK_LEFTOVER ? c.leftovers : c.missing).push_back(name);
}

static int count_mods(const std::string &dir) {
    std::vector<ModInfo> buf(MOD_MAX);
    return modini_scan(dir.c_str(), buf.data(), MOD_MAX, nullptr, nullptr);
}

static bool is_archive(const std::string &name) {
    std::string low;
    for (char c : name) low += (char)(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    for (const char *ext : {".zip", ".7z", ".rar"}) {
        size_t n = strlen(ext);
        if (low.size() > n && low.compare(low.size() - n, n, ext) == 0) return true;
    }
    return false;
}

/* The layout problems of a mods folder (GitHub issue #10): archives not extracted, folders without a
 * mod.ini and, when it holds no mod, the folder it should have been (one level deeper or higher). */
static void mods_scan_layout(const std::string &dir, ModList &l) {
    std::vector<DirEntry> entries;
    if (!list_dir(dir, entries)) return;
    std::sort(entries.begin(), entries.end(), [](const DirEntry &a, const DirEntry &b) { return a.name < b.name; });
    for (const DirEntry &e : entries) {
        if (e.name.empty() || e.name[0] == '.') continue;   /* as modini_scan */
        if (!e.dir && is_archive(e.name)) l.archives.push_back(e.name);
        if (e.dir && !is_file(path_join(path_join(dir, e.name), "mod.ini"))) l.no_ini.push_back(e.name);
    }
    if (!l.mods.empty()) return;
    if (is_file(path_join(dir, "mod.ini"))) {
        std::string d = dir;
        while (d.size() > 1 && (d.back() == '/' || d.back() == '\\')) d.pop_back();
        std::string up = path_dir(d);
        if (!up.empty() && up != d && count_mods(up) > 0) l.parent = up;
        return;
    }
    for (const std::string &name : l.no_ini) {
        std::string sub = path_join(dir, name);
        if (count_mods(sub) > 0) { l.nested = sub; return; }
    }
}

ModList mods_scan(const std::string &dir) {
    ModList l;
    if (dir.empty() || !is_dir(dir)) return l;
    l.folder_ok = true;
    std::vector<ModInfo> buf(MOD_MAX);
    int n = modini_scan(dir.c_str(), buf.data(), MOD_MAX, add_problem, &l);
    if (n > 0) l.mods.assign(buf.begin(), buf.begin() + n);
    for (const ModInfo &m : l.mods) {
        ModCheck c;
        c.runtime_ok = modcheck_runtime_ok(&m) != 0;
        modcheck_files(dir.c_str(), &m, add_check, &c);
        l.checks.push_back(c);
    }
    mods_scan_layout(dir, l);
    return l;
}

ModsAdvice mods_advice(const ModList &found, const std::vector<std::string> &enabled) {
    ModsAdvice a;
    if (!found.folder_ok) return a;
    bool any_on = false;
    for (const std::string &e : enabled) {
        bool here = false;
        for (const ModInfo &m : found.mods) here |= e == m.id;
        any_on |= here;
        if (!here) a.missing.push_back(e);
    }
    if (!found.mods.empty()) {
        if (!any_on) a.hint = ModsHint::NoneOn;
    } else if (!found.nested.empty()) a.hint = ModsHint::Nested, a.folder = found.nested;
    else if (!found.parent.empty()) a.hint = ModsHint::IsOneMod, a.folder = found.parent;
    else if (!found.archives.empty()) a.hint = ModsHint::Archives;
    else if (!found.no_ini.empty()) a.hint = ModsHint::NoModIni;
    return a;
}

std::string mods_backup_root(const std::string &hdd_dir) { return path_join(hdd_dir, "mods-backups"); }

std::vector<std::string> crash_mods(const std::vector<std::string> &tail) {
    static const char REASON[] = "[crash-context] reason:", MODS[] = "[crash-context] mods: ";
    std::vector<std::string> out;
    bool crashed = false;
    for (const std::string &line : tail) {
        if (line.find(REASON) != std::string::npos) crashed = true, out.clear();   /* the last dump counts */
        size_t at = line.find(MODS);
        if (!crashed || at == std::string::npos) continue;
        std::string list = line.substr(at + sizeof MODS - 1);
        size_t pos = 0;
        while (pos < list.size()) {   /* "id version, id version" */
            size_t end = list.find(", ", pos);
            std::string item = list.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
            std::string id = item.substr(0, item.find(' '));
            while (!id.empty() && (id.back() == '\r' || id.back() == ' ')) id.pop_back();
            if (modini_valid_id(id.c_str())) out.push_back(id);
            pos = end == std::string::npos ? list.size() : end + 2;
        }
    }
    return crashed ? out : std::vector<std::string>();
}

bool crash_notice_due(bool running, const std::string &last_log, const std::string &crash_seen,
                      const std::vector<std::string> &mods) {
    return !running && !last_log.empty() && last_log != crash_seen && !mods.empty();
}

std::vector<std::string> mods_enabled(const Profile &p) {
    std::vector<std::string> out;
    std::string cur;
    for (size_t i = 0; i <= p.mods.size(); i++) {
        char c = i < p.mods.size() ? p.mods[i] : ',';
        if (c == ',') {
            if (!cur.empty() && modini_valid_id(cur.c_str())) {
                bool dup = false;
                for (const std::string &e : out) dup |= e == cur;
                if (!dup) out.push_back(cur);
            }
            cur.clear();
        } else if (c != ' ') cur += c;
    }
    return out;
}

bool mod_enabled(const Profile &p, const std::string &id) {
    for (const std::string &e : mods_enabled(p))
        if (e == id) return true;
    return false;
}

void mod_set_enabled(Profile &p, const std::string &id, bool on, const std::vector<ModInfo> &found) {
    std::vector<std::string> cur = mods_enabled(p), next;
    for (const ModInfo &m : found)
        if (m.id == id ? on : mod_enabled(p, m.id)) next.push_back(m.id);
    for (const std::string &e : cur) {   /* enabled ids not in the folder (now) */
        bool listed = false;
        for (const ModInfo &m : found) listed |= e == m.id;
        if (!listed && (e != id || on)) next.push_back(e);
    }
    if (on) {
        bool have = false;
        for (const std::string &e : next) have |= e == id;
        if (!have) next.push_back(id);
    }
    std::string s;
    for (const std::string &e : next) s += (s.empty() ? "" : ",") + e;
    p.mods = s;
}

std::vector<ModAssetsJob> mods_assets_due(const ModList &found, const std::vector<std::string> &enabled, const std::string &mods_dir,
                                          const std::string &disc, const std::string &hdd) {
    std::vector<ModAssetsJob> out;
    for (const ModInfo &m : found.mods) {
        bool on = false;
        for (const std::string &e : enabled) on |= e == m.id;
        if (!on) continue;
        ModAssetsJob j{m.id, m.name, m.name_es, path_join(mods_dir, m.folder), m.version};
        if (modassets_current(j.folder.c_str(), j.id.c_str(), j.version.c_str(), disc.c_str(), hdd.c_str()) == 0) out.push_back(j);
    }
    return out;
}

ModAssetsResult mods_assets_build(const ModAssetsJob &job, const std::string &disc, const std::string &hdd) {
    ModAssetsResult r;
    r.id = job.id;
    MaResult res;
    char err[700] = "";
    int n = modassets_prepare(job.folder.c_str(), job.id.c_str(), job.version.c_str(), disc.c_str(), hdd.c_str(), 0, &res, err, sizeof err);
    r.ok = n >= 0;
    r.built = n == 1 && res.built;
    r.ms = res.ms;
    if (n < 0) r.error = err;
    return r;
}

} // namespace launcher
