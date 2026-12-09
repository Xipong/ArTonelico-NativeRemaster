"""Actual wide target frame packets -> sealed source grid -> ACK -> original actor consumer."""
from items_target_cases import run_target


def main():
    run_target(all_party=False, widescreen=True)


def test_wide_items_target_desktop(raw_aot, wide_stage):
    main()


if __name__ == '__main__':
    main()
