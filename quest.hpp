#pragma once
#include <string_view>
#include <span>
namespace enemies {
struct Objective { std::wstring_view world,pawn; };
inline constexpr Objective objectives[]{
#include "quest_targets.inc"
};
struct Reservations {
    std::span<const Objective> rows{};
    constexpr bool contains(std::wstring_view pawn) const {
        for(auto row:rows) if(row.pawn==pawn) return true;
        return false;
    }
};
constexpr Reservations reserveQuest(std::wstring_view world,bool network){
    if(!network && !world.contains(L"Coop")) return {};
    std::size_t first=0;
    while(first<std::size(objectives) && objectives[first].world!=world) ++first;
    auto end=first;
    while(end<std::size(objectives) && objectives[end].world==world) ++end;
    return {std::span{objectives}.subspan(first,end-first)};
}
}
