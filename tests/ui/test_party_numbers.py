from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shop_packet_sources import run_numbers


def main():
    run_numbers('ui/party_numbers.cpp')


def test_party_numbers(wide_stage):
    main()


if __name__ == '__main__':
    main()
