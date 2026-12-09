from shop_packet_sources import run_numbers


def main():
    run_numbers('shop_preview_numbers.cpp')


def test_shop_preview_numbers(wide_stage):
    main()


if __name__ == '__main__':
    main()
