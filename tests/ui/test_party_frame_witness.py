from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from shop_packet_sources import run_panels


def main():
    run_panels('ui/party_frame_witness.cpp', party=True, extra_runs=[("--capture",)])


def test_party_frame_witness(wide_stage):
    main()


if __name__ == '__main__':
    main()
