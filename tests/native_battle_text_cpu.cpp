#include "at1_battle_text.hpp"
#include <cassert>
#include <iostream>

int main(int argc, char **argv) {
    using namespace at1::battle_text;
    assert(argc == 2);
    const auto installed = load(argv[1]);
    for (const auto &caption : installed.commands) assert(!caption.empty());
    for (const auto &caption : installed.names) assert(!caption.empty());
    assert(installed.headings[0] == U"Рейватейль" && installed.headings[1] == U"Команды");
    assert(installed.stats[0] == U"HP" && installed.stats[1] == U"MP");
    assert((caption_groups(&installed)==CaptionGroups{true,true,true,true}));
    assert((caption_groups(nullptr)==CaptionGroups{}));
    assert((caption_groups(&installed,"0","","0","0")==CaptionGroups{false,true,false,false}));
    assert((caption_groups(nullptr,"","1","1")==CaptionGroups{false,true,true,false}));
    const auto sparse=parse("AT1BATTLE1\nheading.commands\tКоманды\n");
    assert((caption_groups(&sparse)==CaptionGroups{true,true,true,false}));
    const auto numeric_only=parse("AT1BATTLE1\nformat.stats\t{current}/{max}\n");
    assert((caption_groups(&numeric_only)==CaptionGroups{true,true,false,false}));

    const auto edited = parse("\xef\xbb\xbf" "AT1BATTLE1\r\n# Тест\r\n"
                              "battle.command.attack\tУдар\r\nbattle.name.lyner\tЛайнёр\r\n"
                              "heading.reyvateil\tПевица\r\nstat.mp\tМП\r\n");
    assert(edited.commands[0] == U"Удар" && edited.names[0] == U"Лайнёр");
    assert(edited.headings[0] == U"Певица" && edited.stats[1] == U"МП");
    assert(text_or(edited.names[1], installed.names[1]) == U"Орика");

    for (const auto input : {
        "WRONG\n",
        "AT1BATTLE1\nunknown\tАтака\n",
        "AT1BATTLE1\nstat.mp\tМП\nstat.mp\tMP\n",
        "AT1BATTLE1\nstat.hp HP\n",
        "AT1BATTLE1\nstat.hp\t  \n",
        "AT1BATTLE1\nstat.hp\tHP\tMP\n",
        "AT1BATTLE1\nbattle.command.attack\t攻撃\n",
        "AT1BATTLE1\nstat.mp\t\xed\xa0\x80\n",
        "AT1BATTLE1\nbattle.name.lyner\t01234567890123456789012345678901234567890\n",
    }) {
        bool rejected = false;
        try { (void)parse(input); }
        catch (const std::runtime_error &e) { rejected = std::string_view(e.what()).starts_with("battle text line "); }
        assert(rejected);
    }
    std::cout << "editable battle text: all 22 shipped entries, sparse Cyrillic edits, BOM and malformed input passed\n";
}
