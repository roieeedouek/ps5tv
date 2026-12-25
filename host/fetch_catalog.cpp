// PS5Tv - Writes assets/catalog.json, the channel list built into the app.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/save_file.hpp"
#include "tv/catalog.hpp"

#include <cstdio>
#include <ctime>

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    tv::http::init();
    tv::Catalog catalog;
    std::string error;
    if (!tv::fetch_catalog(std::time(nullptr), {}, {}, &catalog, &error))
    {
        std::fprintf(stderr, "fetching the channel list failed: %s\n", error.c_str());
        return 1;
    }
    hui::save::write_atomic(argv[1], tv::write_catalog(catalog));
    std::fprintf(stderr, "%zu channels, %zu countries, %zu languages, %zu categories\n", catalog.channels.size(),
                 catalog.countries.size(), catalog.languages.size(), catalog.categories.size());
    return 0;
}
