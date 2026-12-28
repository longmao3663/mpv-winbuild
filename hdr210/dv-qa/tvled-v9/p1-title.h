// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "p1-mpls-timeline.h"
#include <string>
#include <format>

namespace p1film {
namespace bd=tvled_p1_mpls;
struct Title {
    bd::Timeline timeline;
    struct Item {std::string path;int64_t origin_us;};
    std::vector<Item> items;
    // mpv EDL start is an absolute demux timestamp, length is a duration.
    // UTF-8 byte counts keep commas, semicolons and '%' in filenames literal.
    std::string audio_url()const{
        bd::require(items.size()==timeline.clips().size(),"incomplete title");
        std::string out="edl://";
        for(size_t i=0;i<items.size();++i){
            const auto& c=timeline.clips()[i];
            const auto& path=items[i].path;
            out+=std::format("%{}%{},{:.9f},{:.9f};",path.size(),path,c.in90/90000.,(c.out90-c.in90)/90000.);
        }
        return out;
    }
};
}
