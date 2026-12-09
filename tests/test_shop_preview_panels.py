from shop_packet_sources import run_panels


def main():
    run_panels('shop_preview_panels.cpp')


def test_shop_preview_panels(wide_stage):
    main()


if __name__ == '__main__':
    main()
