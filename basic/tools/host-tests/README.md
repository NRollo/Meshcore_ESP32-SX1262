# Host protocol tests

The MeshCore companion's protocol logic (mesh, chat and command layers) is compiled on the
host against fake radio/BLE/NVS back ends (`harness.c`, `stub/`) and driven from Python with
an independent implementation of MeshCore's crypto and packet formats (`mcsim.py`, built on the
`cryptography` package and the MeshCore docs). The tests therefore check wire compatibility:
Ed25519 advert signatures, ECDH shared secrets, AES/HMAC payloads, ACK hashes, path handling,
direct/flood routing and the companion frames the phone app sees.

    pip install cryptography
    python run_tests.py        # needs gcc (e.g. MSYS2 ucrt64) in PATH

`test_basic.py` covers app commands, adverts, channels, texts and ACKs; `test_routing.py` covers
path return, direct routing, contact import/export, signing, datagrams, auto-add and repeating;
`test_text.c` covers the display text sanitiser (`mc_ascii_fold`).
The radio driver, BLE stack, NVS and the LVGL display code are not exercised here - those need hardware.
