"""Exercise the production in-process environment installer with inert Win32 calls."""


def environment_harness(source: str) -> str:
    readers = source[source.index('bool replaced_environment('):source.index('void mkdir_owned(')]
    install = source[source.index('    const auto inherited = current_environment();'):
                     source.index('    require(SetCurrentDirectoryW(p.data.c_str())')]
    return readers + r'''
Settings installed_environment;
int _wputenv_s(const wchar_t *key, const wchar_t *value) {
    const auto name=lower(W(key));
    if(*value)installed_environment[name]=value;
    else installed_environment.erase(name);
    return 0;
}
std::vector<wchar_t> environment(const Plan &p) {
    installed_environment.clear();
    for(const auto *at=inherited.data();*at;at+=wcslen(at)+1) {
        const W item(at);const auto eq=item.find(L'=');
        installed_environment[lower(item.substr(0,eq))]=item.substr(eq+1);
    }
''' + install + r'''
    std::vector<wchar_t> result;
    for(const auto &[key,value]:installed_environment) {
        const auto item=key+L'='+value;
        result.insert(result.end(),item.begin(),item.end());result.push_back(0);
    }
    result.push_back(0);return result;
}
'''
