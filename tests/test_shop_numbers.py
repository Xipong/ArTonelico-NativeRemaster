from shop_packet_sources import run_numbers


def main():
    run_numbers('shop_numbers.cpp')


def test_shop_numbers(wide_stage):
    main()


if __name__ == '__main__':
    main()
