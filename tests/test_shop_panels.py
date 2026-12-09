from shop_packet_sources import run_panels


def main():
    run_panels('shop_panels.cpp', extra_runs=(('preview',), ('footer',), ('highlight',)))


def test_shop_panels(wide_stage):
    main()


if __name__ == '__main__':
    main()
