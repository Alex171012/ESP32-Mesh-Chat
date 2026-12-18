/* serial.js — проводной Web Serial транспорт (этап 10).
 *
 * Контракт транспорта — WEB_CLIENT_PLAN §4, зеркалирует mock.js:
 *   команды: connect, disconnect, send, getNodes, getName, setName,
 *            clearName, ping
 *   события: link, status, msg, nodes, name, pong, err
 *
 * Линк — SERIAL_API §1–3: USB-CDC 115200 8N1, строки JSON + '\n'.
 * Логи платы (не-{ строки) игнорируются построчным парсером protocol.js.
 *
 * Ограничения (SERIAL_API §1):
 *  - requestPort() ТОЛЬКО из обработчика клика — автоподключение
 *    при загрузке страницы невозможно.
 *  - Нужен secure context: http://localhost или HTTPS, не file://.
 *  - Порт один: перед прошивкой/монитором закрыть порт в клиенте.
 */

var serial = (function () {
  "use strict";

  var handlers = {};

  var L = (typeof blelog !== "undefined") ? blelog :
          { log: function () {}, warn: function () {}, error: function () {} };

  function describe(e) {
    if (!e) return "unknown";
    var name = e.name || (e.constructor && e.constructor.name) || "Error";
    var msg = e.message || String(e);
    return name + ": " + msg;
  }

  /* ---- Состояние подключения ---- */
  var port = null;            /* SerialPort — переживает переоткрытие */
  var filterlessRetry = false; /* после пустого диалога с фильтром 303A:
                                  следующий клик показываем все COM-порты
                                  (планшет/нестандартный VID) */
  var reader = null;
  var writer = null;
  var connected = false;
  var feeder = null;
  var readLoop = null;
  var stopReading = false;
  var tickTimer = null;
  var portLabel = null;

  var pendingSendId = null;
  /* Review P1-4: несколько одновременных отправок. cid → localId (ожидают
   * accepted), gwId → localId (принятые шлюзом, ждут sent/delivered/failed). */
  var pendingByCid = {};
  var gwToLocal = {};

  function mapStatusId(gatewayId) {
    if (gatewayId == null || gatewayId === "local") {
      return pendingSendId || gatewayId;
    }
    if (gwToLocal[gatewayId]) return gwToLocal[gatewayId];
    return gatewayId;
  }

  function resolveStatusId(o) {
    var cid = o.client_id || o.cid || null;
    var gid = (o.id != null && o.id !== "local") ? String(o.id) : null;
    if (cid && pendingByCid[cid]) {
      if (gid) gwToLocal[gid] = cid;
      if (o.state === "accepted" || o.state === "failed") delete pendingByCid[cid];
      /* failed без gw id чистим маппинг позже по тайм-ауту шлюза */
      return cid;
    }
    if (gid && gwToLocal[gid]) {
      var local = gwToLocal[gid];
      if (o.state === "delivered" || o.state === "failed") delete gwToLocal[gid];
      return local;
    }
    return mapStatusId(o.id);
  }

  /* ---- Вспомогательные ---- */
  function on(event, cb) {
    if (!handlers[event]) handlers[event] = [];
    handlers[event].push(cb);
  }

  function fire(event, payload) {
    var list = handlers[event] || [];
    for (var i = 0; i < list.length; i++) {
      try { list[i](payload); }
      catch (e) { console.error("[serial:" + event + "]", e); }
    }
  }

  function err(code, msg) {
    fire("err", { code: code, msg: msg });
    console.warn("[serial]", code, msg || "");
  }

  /* Отправить объект одной строкой JSON + '\n' */
  function sendFrame(obj) {
    if (!writer || !connected) return false;
    var bytes = protocol.encode(obj);
    var p = writer.write(bytes).catch(function (e) {
      L.error("write", "writer.write → " + describe(e));
      err("write_failed", describe(e));
    });
    if (p && p.catch) p.catch(function () {});
    return true;
  }

  /* ---- Приём: строки → JSON ---- */
  function handleFrames(frames) {
    for (var i = 0; i < frames.length; i++) {
      var o = frames[i];
      if (!o || !o.t) continue;
      L.log("кадр", JSON.stringify(o).slice(0, 160));

      switch (o.t) {
        case "ready":
          /* Шлюз перезагрузился или порт открыт заново: новая сессия */
          L.log("ready", "node=" + o.node + " session=" + o.session);
          state.setSelf(o.node != null ? o.node : null,
                        o.session != null ? o.session : null);
          fire("link", { connected: true, gateway: o.node != null ? o.node : null,
                          port: portLabel });
          fire("status", { kind: "ready", node: o.node, session: o.session,
                            port: portLabel });
          break;

        case "msg":
          fire("msg", o);
          break;

        case "status":
          fire("status", {
            id: resolveStatusId(o),
            gw_id: (o.id && o.id !== "local") ? o.id : null,
            client_id: o.client_id || o.cid || null,
            state: o.state,
            path: o.path,
            hops: o.hops,
            rtt_ms: o.rtt_ms
          });
          break;

        case "nodes":
          fire("nodes", o.list || []);
          break;

        case "name":
          fire("name", { name: (o.name === undefined ? null : o.name),
                         assigned: !!o.assigned });
          break;

        case "pong":
          fire("pong", { id: o.id, rtt_ms: o.rtt_ms });
          break;

        case "link":
          if (o.connected && o.gateway != null) {
            fire("link", { connected: true, gateway: o.gateway, port: portLabel });
          } else if (!o.connected) {
            fire("link", { connected: false });
          }
          break;

        case "err":
          err(o.code || "err", o.msg);
          break;

        default:
          L.warn("кадр", "неизвестный тип: " + o.t + " " + JSON.stringify(o));
      }
    }
  }

  function startReader() {
    feeder = protocol.createFeeder(function (msg) {
      L.warn("feeder", msg);
    });
    stopReading = false;
    var decoder = new TextDecoder();
    var textBuf = "";
    readLoop = (function pump() {
      if (stopReading || !reader) return Promise.resolve();
      return reader.read().then(function (res) {
        if (res.done) return;
        if (res.value && res.value.length) {
          L.log("serial", res.value.length + " байт");
          textBuf += decoder.decode(res.value, { stream: true });
          var frames = feeder(textBuf);
          textBuf = "";
          if (frames && frames.length) handleFrames(frames);
        }
        return pump();
      }).catch(function (e) {
        if (!stopReading) {
          L.error("read_failed", describe(e));
          err("read_failed", describe(e));
          onPortLost("read");
        }
      });
    })();
  }

  function onPortLost(reason) {
    if (!connected) return;
    connected = false;
    stopTick();
    fire("link", { connected: false, reason: reason || "disconnect" });
  }

  /* ---- Подключение ---- */

  function connect() {
    if (connected) return;
    if (!navigator.serial) {
      err("no_web_serial",
          "Web Serial недоступен. Нужен Chrome/Edge на десктопе и http://localhost");
      return;
    }
    if (!port) {
      fire("link", { connecting: true });
      L.log("connect", "запрашиваю выбор COM-порта (фильтр 303A)");
      var filters = [];
      var hadFilter = false;
      try {
        if (!filterlessRetry && CONFIG.SERIAL_VENDOR_ID) {
          filters = [{ usbVendorId: CONFIG.SERIAL_VENDOR_ID }];
          hadFilter = true;
        }
      } catch (e) { filters = []; hadFilter = false; }
      navigator.serial.requestPort({ filters: filters }).then(function (p) {
        port = p;
        try { portLabel = "COM"; } catch (e) { portLabel = null; }
        L.log("connect", "порт выбран");
        return doOpen();
      }).catch(function (e) {
        if (e && e.name === "NotFoundError") {
          if (hadFilter) {
            /* С фильтром 303A пусто: устройство может не enumerироваться
             * под этим VID (планшет/хаб) или Windows не видит COM.
             * Следующий клик «Подключить» покажет все порты без фильтра. */
            filterlessRetry = true;
            L.warn("connect", "с фильтром 303A пусто; повтор без фильтра следующим кликом");
            err("no_filtered_port",
                "Плат с USB VID 303A не видно. Нажмите «Подключить» ещё раз — покажем все COM-порты. Если и там пусто, проверьте в Диспетчере устройств, видит ли Windows COM-порт платы.");
          } else {
            L.log("connect", "диалог закрыт без выбора (NotFoundError)");
          }
          fire("link", { connected: false, reason: "user" });
        } else if (e && e.name === "SecurityError") {
          /* requestPort вне жеста (например, автореконнект по таймеру) */
          L.warn("connect", "нужен клик пользователя (SecurityError)");
          fire("link", { connected: false, reason: "user" });
        } else {
          L.error("connect", "requestPort → " + describe(e));
          err("request_failed", describe(e));
          fire("link", { connected: false, reason: "user" });
        }
      });
      return;
    }
    /* Порт уже выбирали: переоткрыть без диалога (работает и без жеста) */
    fire("link", { connecting: true });
    L.log("connect", "переоткрываю ранее выбранный порт");
    doOpen();
  }

  function doOpen() {
    if (!port) {
      err("no_device", "Порт не выбран");
      fire("link", { connected: false });
      return Promise.resolve();
    }
    L.log("serial", "open({baudRate:" + CONFIG.SERIAL_BAUD + "}) …");
    return port.open({ baudRate: CONFIG.SERIAL_BAUD }).then(function () {
      L.log("serial", "порт открыт");
      try {
        var info = port.getInfo ? port.getInfo() : {};
        portLabel = (info && info.usbVendorId)
          ? "USB " + info.usbVendorId.toString(16) + ":" +
            (info.usbProductId != null ? info.usbProductId.toString(16) : "?")
          : "COM";
      } catch (e) { portLabel = "COM"; }
      writer = port.writable ? port.writable.getWriter() : null;
      reader = port.readable ? port.readable.getReader() : null;
      if (!reader || !writer) throw new Error("no streams");
      connected = true;
      L.log("serial", "потоки взяты, ждём ready от платы");
      fire("link", { connected: true, gateway: null, port: portLabel });
      startTick();
      startReader();
      /* Review P2-7: ready приходит только при загрузке; при переоткрытии
       * порта без reset плата молчит — явно запрашиваем идентификацию. */
      try { sendFrame({ t: "hello" }); } catch (e) {}
      /* ready придёт сам из платы; запросим следом узлы и имя */
    }).catch(function (e) {
      connected = false;
      try { if (reader) reader.releaseLock(); } catch (x) {}
      try { if (writer) writer.releaseLock(); } catch (x) {}
      reader = writer = null;
      L.error("connect_failed", describe(e));
      if (e && (e.name === "InvalidStateError" || /уже|busy|open/i.test(describe(e)))) {
        err("port_busy", "Порт занят — закройте монитор/другую вкладку");
      } else {
        err("connect_failed", describe(e));
      }
      fire("link", { connected: false, reason: "connect" });
    });
  }

  function startTick() {
    stopTick();
    tickTimer = setInterval(function () {
      if (!connected) return;
      fire("status", { kind: "tick" });
    }, 1000);
  }
  function stopTick() {
    if (tickTimer) { clearInterval(tickTimer); tickTimer = null; }
  }

  function disconnect(reason) {
    L.log("disconnect", "отключение (reason=" + (reason || "user") + ")");
    stopReading = true;
    var wasConnected = connected;
    connected = false;
    stopTick();
    var p = Promise.resolve();
    try {
      if (reader) {
        var r = reader;
        reader = null;
        p = p.then(function () { return r.cancel().catch(function () {}); });
      }
    } catch (e) {}
    p = p.then(function () {
      try { if (writer) writer.releaseLock(); } catch (e) {}
      try { if (reader) reader.releaseLock(); } catch (e) {}
      writer = null;
      if (port) {
        return port.close().catch(function () {});
      }
    }).then(function () {
      if (wasConnected || reason === "user") {
        fire("link", { connected: false, reason: reason || "user" });
      }
    });
    return p;
  }

  /* ---- Команды ---- */

  function send(cmd) {
    if (!connected) {
      err("not_connected", "Нет подключения к шлюзу");
      return null;
    }
    var localId = "serial-" + Date.now().toString(36) + "-" +
                  Math.random().toString(36).slice(2, 7);
    pendingSendId = localId;
    pendingByCid[localId] = true;

    sendFrame({
      t: "send",
      dst: cmd.dst || 0,
      text: cmd.text,
      ack: cmd.ack !== false,
      cid: localId
    });
    return localId;
  }

  function getNodes() {
    if (connected) sendFrame({ t: "nodes" });
  }

  function ping() {
    if (!connected) return;
    var id = (ping._seq = (ping._seq || 0) + 1);
    sendFrame({ t: "ping", id: id });
  }

  function getName() {
    if (connected) sendFrame({ t: "get_name" });
  }

  function setName(name) {
    if (connected) sendFrame({ t: "set_name", name: name });
    else err("not_connected", "Нет подключения к шлюзу");
  }

  function clearName() {
    if (connected) sendFrame({ t: "clear_name" });
    else err("not_connected", "Нет подключения к шлюзу");
  }

  /* Системные события порта: выдернули кабель */
  if (typeof navigator !== "undefined" && navigator.serial) {
    navigator.serial.addEventListener("disconnect", function () {
      L.warn("disconnect", "navigator.serial disconnect (кабель/плата)");
      stopReading = true;
      try { if (reader) reader.releaseLock(); } catch (e) {}
      try { if (writer) writer.releaseLock(); } catch (e) {}
      reader = writer = null;
      onPortLost("disconnect");
    });
  }

  return {
    isMock: false,
    on: on,
    connect: connect,
    disconnect: disconnect,
    send: send,
    getNodes: getNodes,
    ping: ping,
    getName: getName,
    setName: setName,
    clearName: clearName
  };
})();
