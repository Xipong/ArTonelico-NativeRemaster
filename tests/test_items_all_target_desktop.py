"""Actual target draw -> presented ACK -> checked mover -> original selector/actor consumer."""
from items_target_cases import run_target


def main():
    run_target(all_party=True, widescreen=False)


def test_items_all_target_desktop(raw_aot):
    main()


if __name__ == '__main__':
    main()
