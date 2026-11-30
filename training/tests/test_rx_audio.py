"""The plain decoder's receiver-audio runner's analysis (kz4ap_proto.rx_audio): pooled CER and the shown speed's check, from a
rounded score table."""

import csv

from kz4ap_proto.rx_audio import FIELDS, pooled, read_table, speed_ok


def test_pooled_cer_and_speed_from_a_table(tmp_path):
    rows = [dict.fromkeys(FIELDS, "") for _ in range(3)]
    for r, (e, s, shown, true) in zip(rows, ((10, 100, 15.0, 15.5), (30, 200, 7.0, 15.0), (0, 50, 0.0, 12.0))):
        r.update(edits=e, symbols=s, pane_wpm=shown, last_sender_wpm=true, name=f"x{e}")
    path = tmp_path / "t.csv"
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=FIELDS, lineterminator="\n")
        w.writeheader()
        w.writerows(rows)
    back = read_table(path)
    assert pooled(back) == (40, 350, 40 / 350)
    assert speed_ok(back) == (1, 3)  # 15.0 of 15.5 within 1.25x; 7 of 15 is not; none shown is not
