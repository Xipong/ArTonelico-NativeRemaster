from shop_packet_sources import run_panels


def main():
    run_panels('shop_footer_panels.cpp')


def test_shop_footer_panels(wide_stage):
    main()


if __name__ == '__main__':
    main()
