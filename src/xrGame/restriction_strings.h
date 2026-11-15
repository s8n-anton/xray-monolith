#pragma once

// Restrictor names are level-owned. Lists must not assume a small anomaly count.
namespace restriction_strings
{
    inline xr_vector<xr_string> split(const char* value)
    {
        xr_vector<xr_string> result;
        if (!value || !*value)
            return result;
        const char* first = value;
        for (const char* p = value;; ++p)
        {
            if (*p != ',' && *p)
                continue;
            result.emplace_back(first, static_cast<u32>(p - first));
            if (!*p)
                break;
            first = p + 1;
        }
        return result;
    }

    inline xr_string combine(const xr_vector<xr_string>& names)
    {
        xr_string result;
        bool first = true;
        for (const auto& name : names)
        {
            if (!first)
                result += ',';
            result += name;
            first = false;
        }
        return result;
    }

    inline xr_string normalize(const char* value)
    {
        auto names = split(value);
        std::sort(names.begin(), names.end());
        return combine(names);
    }

    inline xr_string join(const char* base, const char* update)
    {
        auto names = split(base);
        xr_set<xr_string> present;
        present.insert(names.begin(), names.end());
        for (const auto& name : split(update))
            if (present.insert(name).second)
                names.push_back(name);
        return combine(names);
    }

    inline xr_string difference(const char* base, const char* update)
    {
        auto names = split(base);
        const auto update_names = split(update);
        xr_set<xr_string> removed;
        removed.insert(update_names.begin(), update_names.end());
        names.erase(std::remove_if(names.begin(), names.end(), [&](const xr_string& name)
        {
            return removed.find(name) != removed.end();
        }), names.end());
        return combine(names);
    }
}
