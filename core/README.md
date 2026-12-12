# Core engine

Portable C99 irrigation engine: data model, scheduler, cycle/soak, master valve, weather
adjustment (percent and FAO-56 water balance), skip rules, JSON (de)serialisation.
No platform dependencies; the ESP32 firmware links it as an ESP-IDF component.

## Host tests

```sh
cmake -S core -B build/core && cmake --build build/core && ctest --test-dir build/core --output-on-failure
```

Built with AddressSanitizer and UBSan.
