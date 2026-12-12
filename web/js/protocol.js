/* protocol.js — построчные JSON-кадры + '\n' (SERIAL_API §3)
 * Чистые функции: без DOM, без транспорта.
 * ES5-совместимая (без arrow/const/template).
 *
 * Формат: одна строка — один JSON, терминатор '\n' ('\r\n' тоже ок).
 * Строки, не начинающиеся с '{' (логи платы), молча отбрасываются.
 * История SOF|len|CRC16 (BLE) сохранена в тэге ble-baseline.
 */

var protocol = (function () {
  "use strict";

  function utf8Encode(str) {
    return new TextEncoder().encode(str);
  }

  function utf8Decode(bytes) {
    return new TextDecoder("utf-8", { fatal: false }).decode(bytes);
  }

  /* ---- encode: объект → байты строки JSON + '\n' ---- */
  function encode(obj) {
    var line = JSON.stringify(obj) + "\n";
    return utf8Encode(line);
  }

  /* ---- decode: байты/строка одной строки → объект; null при ошибке ---- */
  function decode(chunk) {
    var line = (chunk instanceof Uint8Array) ? utf8Decode(chunk) : String(chunk);
    line = line.replace(/^\s+|\s+$/g, "");
    if (!line || line.charAt(0) !== "{") return null;
    try {
      return JSON.parse(line);
    } catch (e) {
      return null;
    }
  }

  /* ---- Буфер приёма: делим поток по '\n', парсим только '{'-строки ---- */
  function createFeeder(onError) {
    var buf = "";

    return function feed(chunk) {
      if (chunk instanceof Uint8Array) {
        buf += utf8Decode(chunk);
      } else if (typeof chunk === "string") {
        buf += chunk;
      }
      var frames = [];

      for (;;) {
        var nl = buf.indexOf("\n");
        if (nl < 0) break;
        var line = buf.slice(0, nl);
        buf = buf.slice(nl + 1);
        /* обрезаем \r и пробелы */
        line = line.replace(/\r$/, "").replace(/^\s+|\s+$/g, "");
        if (!line) continue;
        if (line.charAt(0) !== "{") {
          /* лог платы — не ошибка, молча пропускаем */
          continue;
        }
        if (line.length > 2048) {
          if (onError) onError("слишком длинная строка: " + line.length);
          continue;
        }
        var obj = null;
        try {
          obj = JSON.parse(line);
        } catch (e) {
          if (onError) onError("битый JSON: " + line.slice(0, 80));
          continue;
        }
        frames.push(obj);
      }
      return frames;
    };
  }

  return { encode: encode, decode: decode, createFeeder: createFeeder };
})();
