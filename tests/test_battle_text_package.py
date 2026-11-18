"""The portable exporter accepts the same UTF-8 table grammar as the runtime."""
import pytest
import test_package_port as fixtures


port = fixtures.port


def test_battle_text_accepts_bom_crlf_and_sparse_captions():
    content = '\ufeffAT1BATTLE1\r\n# Примечание\r\nbattle.command.attack\tЁлка!\r\nheading.commands\tКоманды\r\nstat.hp\tОЗ\r\n'
    port.validate_ru_battle_text(content.encode('utf-8'))
    port.validate_ru_battle_text(b'AT1BATTLE1')


@pytest.mark.parametrize('content', [
    b'AT1TEXT1\nbattle.command.attack\tTest',
    b'AT1BATTLE1\nbattle.command.attax\tTest',
    b'AT1BATTLE1\nbattle.command.attack\tTest\nbattle.command.attack\tAgain',
    b'AT1BATTLE1\nbattle.command.attack\t   ',
    b'AT1BATTLE1\nbattle.command.attack\t\xff',
    b'AT1BATTLE1\nbattle.command.attack\t' + b'x' * 41,
    b'AT1BATTLE1\n#' + b'x' * 16384,
])
def test_battle_text_rejects_invalid_payload(content):
    with pytest.raises(ValueError):
        port.validate_ru_battle_text(content)


def test_battle_text_requires_native_player_labels_and_paired_russian_packages():
    flags = ['--ru-opening-package', 'opening', '--ru-ui-package', 'ui', '--ru-battle-text', 'editable']
    args = port.parser().parse_args(['--player', *flags])
    with pytest.raises(ValueError, match='--native-labels-package'):
        port.validate_ru_options(args)
    args = port.parser().parse_args(['--player', *flags, '--native-labels-package', 'labels'])
    assert port.validate_ru_options(args)
    args.renderer = 'pcsx2'
    with pytest.raises(ValueError, match='native PLAYER-only'):
        port.validate_ru_options(args)
