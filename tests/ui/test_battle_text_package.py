"""Export a caption table with the Russian PLAYER and read it back from the ZIP."""
from pathlib import Path
import shutil
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_native_only_package import fixture as player_export
from test_native_texture_label_integration import caption_catalog


def test_export_caption_table_and_reject_damaged_edits(player_export):
    case = player_export
    guide = Path("docs/localization/native-battle-captions.md")
    (case.project / guide.parent).mkdir(parents=True, exist_ok=True)
    shutil.copyfile(Path(__file__).resolve().parents[2] / guide, case.project / guide)
    labels = case.root / "menu.at1labels"
    labels.write_bytes(caption_catalog(case.project))
    captions = case.root / "battle.at1text"
    valid = "\ufeffAT1BATTLE1\r\n# Тест\r\nbattle.command.attack\tЁлка!\r\nformat.stats\t{max}/{current}\r\nformat.burst\t{{{value}}}%"
    captions.write_bytes(valid.encode())
    options = [*case.ru_flags(), "--native-labels-package", str(labels), "--ru-battle-text", str(captions)]
    case.call(*options)
    with zipfile.ZipFile(case.destination) as archive:
        assert archive.read("localization/ru-opening/battle.at1text") == valid.encode()
    case.destination.unlink()
    for invalid in [b"AT1TEXT1\n", b"AT1BATTLE1\nunknown\ttext", b"AT1BATTLE1\nstat.hp\t\xff",
                    b"AT1BATTLE1\nstat.hp\tHP\nstat.hp\tHP", b"AT1BATTLE1\nformat.stats\t{max}/{wrong}",
                    b"AT1BATTLE1\nformat.burst\t{value}}", b"AT1BATTLE1\n#" + b"x" * 16384]:
        captions.write_bytes(invalid)
        assert case.call(*options, success=False)["error"]
        assert not case.destination.exists()
    captions.write_bytes(valid.encode())
    assert case.call(*case.ru_flags(), "--ru-battle-text", str(captions), success=False)["error"]
    assert not case.destination.exists()
