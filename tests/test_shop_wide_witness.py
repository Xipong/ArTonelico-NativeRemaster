from shop_packet_sources import run_panels


def main():
    run_panels('shop_wide_witness.cpp')


def test_shop_wide_witness(wide_stage):
    main()


if __name__ == '__main__':
    main()
