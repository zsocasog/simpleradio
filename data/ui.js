/* SimpleRadio interface: same device APIs and shared firmware/LCD theme. */
(function () {
  "use strict";
  const U = window.SRUI = { ready: false, ordering: false, localTab: "overview", connectionKind: "", committing: "", draft: {}, file: null, otaBusy: false };
  const id = name => document.getElementById(name);
  const tr = (key, fallback, vars) => window.srT ? window.srT(key, fallback, vars) : fallback;
  const esc = value => String(value ?? "").replace(/[&<>"']/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
  const visible = (node, show) => { if (node) { node.hidden = !show; node.classList.toggle("hidden", !show); } };
  const make = (tag, className, text) => { const n = document.createElement(tag); if (className) n.className = className; if (text !== undefined) n.textContent = text; return n; };
  const addMarkup = (parent, html) => { const template = document.createElement("template"); template.innerHTML = html; parent.appendChild(template.content); };
  const scriptSource = document.currentScript?.getAttribute("src") || "";
  const assetQuery = scriptSource.includes("?") ? "?" + scriptSource.split("?")[1].split("#")[0] : "";
  const signatureShape = [92,142,204,126,232,166,108,190,248,154,212,116,132,226,172,104,198,244,150,214,122,184,236,138];
  U.icon = (name, viewBox = "0 0 24 24") => '<svg class="ui-icon" viewBox="' + esc(viewBox) + '" aria-hidden="true" focusable="false"><use href="' + esc("icons.svg" + assetQuery + "#" + name) + '"></use></svg>';
  const disclosureLabel = (node, label) => { node.innerHTML = U.icon("chevron-right") + '<span>' + esc(label) + '</span>'; };
  const button = (label, iconName, action, className = "quiet-button") => {
    const n = make("button", className); n.type = "button"; n.setAttribute("aria-label", label); n.title = label;
    n.innerHTML = (iconName ? U.icon(iconName) : "") + '<span>' + esc(label) + '</span>'; n.onclick = action; return n;
  };
  const iconButton = (n, name) => {
    if (!n) return; n.dataset.uiIcon = name; n.dataset.idleLabel = n.title || n.getAttribute("aria-label") || n.textContent.trim();
    n.setAttribute("aria-label", n.dataset.idleLabel); n.innerHTML = U.icon(name); n.classList.add("ui-icon-button");
  };
  U.feedback = (n, state, label) => {
    if (!n.dataset.uiIcon) return false;
    n.innerHTML = U.icon(({ pending: "pencil", busy: "refresh", success: "check", error: "x" })[state] || n.dataset.uiIcon);
    n.disabled = state === "busy"; n.setAttribute("aria-busy", String(state === "busy"));
    n.title = label || (state === "idle" ? n.dataset.idleLabel : tr("save." + ({ pending: "pending", success: "done", error: "error", busy: "busy" }[state] || "idle"), n.dataset.idleLabel));
    n.classList.toggle("is-saving", state === "busy"); n.classList.toggle("is-error", state === "error");
    return true;
  };
  function dialog(name, title) {
    const n = make("dialog", "side-dialog"); n.id = name;
    const head = make("header", "dialog-head"); const h = make("h2", "", title); h.id = name + "Title";
    n.setAttribute("aria-labelledby", h.id); head.append(h, button(tr("ui.close", "Bezárás"), "x", () => n.close(), "ui-icon-button"));
    const body = make("div", "dialog-body"); n.append(head, body); document.body.appendChild(n);
    n.addEventListener("click", e => {
      if (e.target !== n || n.dataset.dismissOnBackdrop === "false") return;
      const { left, right, top, bottom } = n.getBoundingClientRect();
      if (e.clientX < left || e.clientX >= right || e.clientY < top || e.clientY >= bottom) n.close();
    });
    return n;
  }
  function openDialog(n) {
    if (!n.open) { n.showModal(); document.body.classList.add("has-dialog"); }
  }
  function closeMenus(except) {
    document.querySelectorAll(".station-menu[open]").forEach(n => { if (n !== except) n.open = false; });
  }
  // Keep the trigger and the actions visible together, even above a mobile keyboard.
  function popupPosition(anchor, width, height, bounds, gap) {
    const below = bounds.bottom - anchor.bottom - gap;
    const above = anchor.top - gap - bounds.top;
    const clamp = (v, min, max) => Math.max(min, Math.min(v, max));
    const left = clamp(anchor.right - width, bounds.left, bounds.right - width);
    if (height <= below) return { left, top: anchor.bottom + gap, maxHeight: below };
    if (height <= above) return { left, top: anchor.top - gap - height, maxHeight: above };

    // Landscape phones often have enough room beside the button.
    const beside = anchor.left - gap - width;
    if (beside >= bounds.left || anchor.right + gap + width <= bounds.right) {
      return {
        left: beside >= bounds.left ? beside : anchor.right + gap,
        top: clamp(anchor.top, bounds.top, bounds.bottom - height),
        maxHeight: bounds.bottom - bounds.top
      };
    }
    const up = above > below;
    return { left, top: up ? bounds.top : anchor.bottom + gap, maxHeight: Math.max(0, up ? above : below) };
  }

  let activePopup, popupFrame;
  function positionPopup() {
    if (!activePopup) return;
    const { anchor, panel, gap, close } = activePopup;
    const rect = anchor.getBoundingClientRect();
    const view = window.visualViewport;
    const x = view?.offsetLeft || 0, y = view?.offsetTop || 0;
    const nav = document.querySelector(".mobile-navigation")?.getBoundingClientRect();
    const header = anchor.closest(".topbar") ? 0 : document.querySelector(".topbar")?.getBoundingClientRect().bottom || 0;
    const bounds = {
      left: x + 8, right: x + (view?.width || document.documentElement.clientWidth) - 8,
      top: Math.max(y, header) + 8,
      bottom: Math.min(y + (view?.height || window.innerHeight), nav?.height ? nav.top : Infinity) - 8
    };
    if (!rect.width || rect.bottom <= bounds.top - 8 || rect.top >= bounds.bottom + 8 ||
        rect.right <= x || rect.left >= bounds.right + 8) {
      close();
      return;
    }
    panel.style.maxWidth = (bounds.right - bounds.left) + "px";
    const height = panel.scrollHeight + panel.offsetHeight - panel.clientHeight;
    const pos = popupPosition(rect, panel.offsetWidth, height, bounds, gap);
    panel.style.left = pos.left + "px";
    panel.style.top = pos.top + "px";
    panel.style.maxHeight = pos.maxHeight + "px";
  }
  function queuePopupPosition() {
    if (activePopup && !popupFrame) popupFrame = requestAnimationFrame(() => { popupFrame = 0; positionPopup(); });
  }
  function trackPopup(anchor, panel, open, gap, close) {
    if (!open && activePopup?.panel !== panel) return;
    activePopup = open ? { anchor, panel, gap, close } : null;
    if (open) {
      panel.scrollTop = 0;
      positionPopup();
    }
  }
  function toggleStationMenu(event) {
    const menu = event.currentTarget;
    if (menu.open) closeMenus(menu);
    trackPopup(menu.firstElementChild, menu.lastElementChild, menu.open, 6, () => { menu.open = false; });
  }
  function setOrdering(ordering) {
    U.ordering = ordering; closeMenus();
    id("stationOrderButton").setAttribute("aria-pressed", String(U.ordering));
    id("stationOrderButton").innerHTML = U.icon(U.ordering ? "check" : "arrows-sort") + '<span>' + esc(U.ordering ? tr("ui.orderDone", "Rendezés kész") : tr("ui.reorder", "Sorrend módosítása")) + "</span>";
    const nextFocus = U.ordering ? id("stationOrderDone") : id("stationListOptions");
    visible(id("stationOrderDone"), U.ordering); visible(id("stationAddButton"), !U.ordering);
    visible(id("stationListOptions").parentElement, !U.ordering);
    renderStations(true);
    nextFocus.focus();
  }
  U.stationRow = (row, station, compact, index) => {
    row.setAttribute("data-user-content", "");
    row.classList.add("clean-station"); row.title = station.name || "";
    // Keep the index outside the artwork node, whose fallback/image can change.
    const badge = row.querySelector(".station-badge");
    const number = row.querySelector(".station-number");
    if (badge && number) {
      const identity = make("span", "station-identity");
      number.textContent = String(index + 1).padStart(2, "0");
      badge.setAttribute("aria-hidden", "true");
      row.insertBefore(identity, number); identity.append(badge, number);
    }
    if (compact) {
      if (station.id === currentStationId) {
        const activity = make("span", "station-playing");
        activity.setAttribute("role", "img");
        activity.setAttribute("aria-label", tr("status.playing", "Lejátszás"));
        // A small excerpt of the shared signature; motion is CSS-only, not FFT.
        [0, 7, 1, 4, 8, 5, 2, 6].forEach((shapeIndex, i) => {
          const bar = make("span", "station-activity-bar");
          bar.style.height = Math.round(signatureShape[shapeIndex] / 248 * 100) + "%";
          bar.style.setProperty("--activity-duration", (1100 + i * 71 % 400) + "ms");
          bar.style.setProperty("--activity-delay", (-i * 173) + "ms");
          activity.appendChild(bar);
        });
        activity.hidden = !playing;
        row.appendChild(activity);
      }
      return;
    }
    row.draggable = U.ordering; row.setAttribute("draggable", String(U.ordering));
    const grip = row.querySelector(".drag-handle"); visible(grip, U.ordering); if (grip) grip.innerHTML = U.icon("grip-vertical");
    const meta = row.querySelector(".item-meta"); if (meta) meta.remove();
    const actions = row.querySelector(".item-actions");
    const [play, up, down, edit, del] = [...actions.children];
    iconButton(play, playing && station.id === currentStationId ? "player-stop" : "player-play"); iconButton(up, "arrow-up"); iconButton(down, "arrow-down");
    visible(up, U.ordering); visible(down, U.ordering);
    const menu = make("details", "station-menu"); const summary = make("summary", "ui-icon-button");
    summary.setAttribute("aria-label", tr("ui.moreActions", "További műveletek")); summary.innerHTML = U.icon("dots");
    const pop = make("div", "station-menu-items"); pop.setAttribute("role", "group");
    const label = (n, name, text) => { n.className = "menu-action"; n.innerHTML = U.icon(name) + "<span>" + esc(text) + "</span>"; const run = n.onclick; n.onclick = e => { menu.open = false; run(e); }; };
    label(edit, "pencil", tr("ui.edit", "Szerkesztés"));
    label(del, "trash", tr("ui.delete", "Törlés")); del.classList.add("danger");
    pop.append(edit);
    pop.append(button(tr("ui.changeLogo", "Logó cseréje"), "photo", () => {
      menu.open = false; summary.focus(); editStation(station, true);
    }, "menu-action"));
    if (!U.ordering) pop.append(button(tr("ui.move", "Áthelyezés"), "arrows-sort", () => setOrdering(true), "menu-action"));
    pop.append(del);
    menu.append(summary, pop); actions.append(menu);
    menu.addEventListener("toggle", toggleStationMenu);
  };
  function logoThumbnail(item) {
    const frame = make("span", "logo-thumb"), image = make("img");
    image.alt = ""; image.loading = "lazy"; image.decoding = "async";
    image.width = image.height = 56;
    image.onerror = () => { frame.innerHTML = U.icon("photo"); };
    image.src = logoUrl(item.path);
    frame.append(image);
    return frame;
  }
  function buildLogoPicker() {
    const picker = id("editLogoPicker"), source = id("editLogo"), filter = id("logoFilter");
    const message = id("logoChoiceStatus");
    const clear = button(tr("logos.clear", "Logó eltávolítása az állomásról"), "x", () => {
      source.value = ""; syncSelection(); source.focus();
    }, "ui-icon-button");
    source.after(clear);
    const input = id("logoBulkInput").cloneNode();
    input.id = "editLogoFiles"; input.hidden = true;
    input.onchange = () => uploadBulkLogos(input.files, input);
    const add = button(tr("logos.add", "Feltöltés a logótárba"), "upload", () => input.click(), "ui-icon-button");
    const reload = button(tr("logos.refresh", "Logótár frissítése"), "refresh", () => loadLogoChoices(), "ui-icon-button");
    document.querySelector(".logo-picker-actions").append(input, add, reload);
    filter.placeholder = tr("logos.search", "Keresés a logók között");
    filter.setAttribute("aria-label", filter.placeholder);
    filter.onkeydown = e => { if (e.key === "Enter") e.preventDefault(); };
    function syncSelection() {
      const current = source.value.trim();
      visible(clear, !!current);
      for (const tile of picker.children) tile.setAttribute("aria-pressed", String(tile.dataset.path === current));
    }
    source.addEventListener("input", syncSelection);
    const fold = value => value.normalize("NFD").replace(/[\u0300-\u036f]/g, "").toLowerCase();
    let status;
    function search() {
      const query = fold(filter.value.trim());
      let found = 0;
      for (const tile of picker.children) {
        tile.hidden = !fold(tile.title).includes(query);
        if (!tile.hidden) found++;
      }
      message.textContent = status === "error" ? tr("ui.logoListError", "A logótár betöltése nem sikerült.") :
        found ? "" : status === "loading" ? tr("logos.loading", "Logók betöltése…") :
        query ? tr("logos.noMatch", "Nincs ilyen logó.") : tr("ui.emptyLogos", "Még nincs feltöltött logó.");
      picker.scrollTop = 0;
    }
    filter.oninput = search;
    return (logos, state) => {
      status = state;
      reload.disabled = state === "loading";
      picker.setAttribute("aria-busy", String(reload.disabled));
      if (state === "loading" && picker.childElementCount) {
        syncSelection(); search(); return;
      }
      if (logos.length <= 8) filter.value = "";
      visible(filter, logos.length > 8);
      picker.replaceChildren();
      for (const item of logos) {
        const name = item.name || item.path;
        const tile = make("button", "logo-choice");
        tile.type = "button"; tile.title = name; tile.dataset.path = item.path;
        tile.setAttribute("aria-label", name);
        const mark = make("span", "logo-check");
        mark.innerHTML = U.icon("check");
        const caption = name.replace(/^station-\d+-/i, "").replace(/\.(png|jpe?g|bmp)$/i, "");
        tile.append(logoThumbnail(item), make("span", "logo-caption", caption), mark);
        tile.onclick = () => { source.value = item.path; syncSelection(); };
        picker.append(tile);
      }
      syncSelection(); search();
      const selected = picker.querySelector('[aria-pressed="true"]');
      if (selected && selected.offsetTop + selected.offsetHeight > picker.clientHeight)
        picker.scrollTop = selected.offsetTop;
    };
  }
  function buildStations() {
    const actions = document.querySelector("#stationsView .page-actions");
    id("stationAddButton").insertAdjacentHTML("afterbegin", U.icon("plus"));
    const menu = make("details", "station-menu station-list-menu");
    const summary = make("summary", "ui-icon-button"); summary.id = "stationListOptions";
    summary.setAttribute("aria-label", tr("ui.listActions", "Listaműveletek")); summary.title = summary.getAttribute("aria-label");
    summary.innerHTML = U.icon("dots");
    const items = make("div", "station-menu-items");
    const order = button(tr("ui.reorder", "Sorrend módosítása"), "arrows-sort", () => setOrdering(true), "menu-action");
    order.id = "stationOrderButton"; order.setAttribute("aria-pressed", "false"); items.append(order);
    const done = button(tr("ui.orderDone", "Rendezés kész"), "check", () => setOrdering(false), "primary");
    done.id = "stationOrderDone"; visible(done, false);
    menu.append(summary, items); actions.append(done, menu);
    menu.addEventListener("toggle", toggleStationMenu);
    const filter = id("savedStationSearch");
    filter.placeholder = tr("ui.savedSearch", "Keresés a mentett állomásokban");
    filter.insertAdjacentHTML("beforebegin", U.icon("search"));
    U.stationDialog = dialog("stationToolsDialog", tr("ui.addStation", "Állomás hozzáadása"));
    const body = U.stationDialog.querySelector(".dialog-body");
    const tabs = make("div", "drawer-tabs");
    for (const [kind, key, fallback] of [["search", "ui.onlineSearch", "Rádió keresése"], ["editor", "ui.manualStation", "Streamcím megadása"]]) {
      const b = button(tr(key, fallback), "", () => kind === "editor" ? openStationEditor() : openStationSearch()); b.dataset.drawerTab = kind; tabs.appendChild(b);
    }
    body.appendChild(tabs);
    const tools = document.querySelector(".station-tools");
    body.appendChild(tools); U.stationPanels = { search: id("stationSearchDrawer"), editor: id("stationEditorDrawer") };
    const libraryTitle = tr("ui.logos", "Logótár");
    U.logoDialog = dialog("stationLogoLibraryDialog", libraryTitle);
    const library = tools.querySelector("article.panel");
    library.querySelector(".panel-head").remove();
    const files = make("ul", "logo-library-files"), message = make("p", "muted");
    message.setAttribute("role", "status"); files.setAttribute("data-user-content", "");
    library.append(make("h3", "", tr("ui.logoList", "Feltöltött logók")), message, files);
    U.logoDialog.querySelector(".dialog-body").append(library);
    const renderPicker = buildLogoPicker();
    U.logoLibrary = (logos, state = "ready") => {
      if (U.stationDialog.open) renderPicker(logos, state);
      if (!U.logoDialog.open) return;
      files.replaceChildren();
      for (const item of logos) {
        const row = make("li");
        row.append(logoThumbnail(item), make("span", "", item.name || item.path));
        files.append(row);
      }
      message.textContent = state === "error" ? tr("ui.logoListError", "A logótár betöltése nem sikerült.") :
        logos.length ? "" : state === "loading" ? tr("logos.loading", "Logók betöltése…") : tr("ui.emptyLogos", "Még nincs feltöltött logó.");
    };
    items.append(button(libraryTitle, "photo", () => {
      menu.open = false; summary.focus(); openDialog(U.logoDialog); id("logoDropZone").focus(); loadLogoChoices();
    }, "menu-action"));
    U.logoDialog.addEventListener("close", () => document.body.classList.remove("has-dialog"));
    U.stationDialog.addEventListener("close", () => {
      id("editLogoPicker").replaceChildren();
      document.body.classList.remove("has-dialog");
    });
    buildPlaylist(items, menu);
  }
  function buildPlaylist(actions, menu) {
    const csv = window.SRPlaylist, msg = (key, vars) => tr("playlist." + key, key, vars);
    const panel = dialog("stationPlaylistDialog", msg("title")); panel.dataset.dismissOnBackdrop = "false";
    U.playlistDialog = panel;
    const body = panel.querySelector(".dialog-body"); body.classList.add("playlist-tools");
    let parsed = null, base = [], revision = 0, busy = false, fileSequence = 0;
    const status = make("p", "playlist-status"); status.id = "playlistStatus"; status.setAttribute("role", "status"); status.setAttribute("aria-live", "polite");
    const file = make("input"); file.type = "file"; file.accept = ".csv,.tsv,text/csv,text/tab-separated-values"; file.id = "playlistFile";
    const fileLabel = make("label", "form-stack", msg("file")); fileLabel.htmlFor = file.id; fileLabel.append(file);
    const modes = make("fieldset", "playlist-modes"); modes.append(make("legend", "", msg("mode")));
    for (const [value, title, description] of [["append", "append", "appendHelp"], ["replace", "replace", "replaceHelp"]]) {
      const label = make("label", "playlist-mode"), radio = make("input"); radio.type = "radio"; radio.name = "playlistMode"; radio.value = value; radio.checked = value === "append";
      radio.id = "playlistMode-" + value; radio.onchange = render;
      const copy = make("span"); copy.append(make("strong", "", msg(title)), make("small", "", msg(description))); label.append(radio, copy); modes.append(label);
    }
    const warning = make("p", "playlist-warning", msg("replaceWarning")); warning.id = "playlistReplaceWarning";
    const summary = make("p", "playlist-summary"); summary.id = "playlistSummary"; summary.setAttribute("aria-live", "polite");
    const errors = make("ul", "playlist-errors"); errors.id = "playlistErrors";
    const preview = make("div", "playlist-preview"); preview.id = "playlistPreview"; preview.tabIndex = 0; preview.setAttribute("role", "region"); preview.setAttribute("aria-label", msg("preview"));
    const submit = button(msg("import"), "", save, "primary"); submit.id = "playlistImport";
    const cancel = button(tr("action.cancel", "Mégse"), "", () => panel.close(), "ghost-btn");
    const controls = make("div", "button-row playlist-actions"); controls.append(submit, cancel);
    const exportButton = button(msg("export"), "", download, "ghost-btn"); exportButton.id = "playlistExport";
    const exportSection = make("section", "playlist-export"); exportSection.append(make("h3", "", msg("exportTitle")), make("p", "muted", msg("exportHelp")), exportButton);
    body.append(exportSection, make("h3", "", msg("importTitle")), fileLabel, make("p", "muted", msg("formatHelp")), modes, warning, summary, errors, preview, controls, status);
    const trigger = button(msg("tools"), "list", async () => {
      menu.open = false; id("stationListOptions").focus();
      openDialog(panel); setStatus(msg("loading"));
      try { await refresh(); setStatus(revision ? "" : msg("firmware"), !revision); } catch (_) { setStatus(msg("loadError"), true); }
      render();
    }, "menu-action"); trigger.id = "stationPlaylistButton"; actions.append(trigger);
    const mode = () => modes.querySelector("input:checked")?.value || "append";
    function setStatus(value, error = false) { status.textContent = value; status.classList.toggle("is-error", error); }
    function setBusy(value) {
      busy = value; panel.setAttribute("aria-busy", String(value));
      panel.querySelectorAll("button,input").forEach(node => { node.disabled = value; }); render();
    }
    async function refresh() { await loadStations(); base = stations.slice(); revision = stationListRevision; }
    function render() {
      const result = parsed ? csv.plan(base, parsed.entries, mode()) : null;
      visible(warning, mode() === "replace"); errors.replaceChildren(); preview.replaceChildren();
      summary.textContent = result ? msg("summary", result) : msg("chooseFile");
      for (const error of parsed?.errors || []) errors.append(make("li", "", error.line ? msg("lineError", { line: error.line, error: msg(error.code) }) : msg(error.code)));
      if (result?.limit) errors.append(make("li", "", msg("limit")));
      if (parsed?.ignoredOvol) errors.append(make("li", "muted", msg("ovolIgnored")));
      if (result && parsed.entries.length) {
        const table = make("table"), head = make("thead"), header = make("tr");
        for (const label of ["#", msg("name"), "URL"]) { const th = make("th", "", label); th.scope = "col"; header.append(th); }
        head.append(header); table.append(head); const rows = make("tbody");
        for (const [index, station] of result.rows.slice(0, 100).entries()) {
          const row = make("tr"); row.append(make("td", "", String(index + 1)), make("td", "", station.name));
          const url = make("td", "playlist-url", station.url); url.title = station.url; row.append(url); rows.append(row);
        }
        table.append(rows); preview.append(table);
        if (result.rows.length > 100) preview.append(make("p", "muted", msg("firstRows")));
      }
      submit.textContent = busy ? msg("saving") : mode() === "replace" ? msg("replaceButton") : msg("import");
      submit.disabled = busy || !parsed?.entries.length || !!parsed.errors.length || !!result?.limit || !revision;
      exportButton.disabled = busy || !base.length;
    }
    file.onchange = async () => {
      const selected = file.files?.[0], sequence = ++fileSequence; parsed = null; setStatus(""); render();
      if (!selected) return;
      if (selected.size > csv.MAX_BYTES) { setStatus(msg("limit"), true); return; }
      try {
        const raw = new Uint8Array(await selected.arrayBuffer()); let text;
        if (raw[0] === 255 && raw[1] === 254) text = new TextDecoder("utf-16le", { fatal: true }).decode(raw);
        else if (raw[0] === 254 && raw[1] === 255) text = new TextDecoder("utf-16be", { fatal: true }).decode(raw);
        else {
          try { text = new TextDecoder("utf-8", { fatal: true }).decode(raw); }
          catch (_) { text = new TextDecoder("windows-1250", { fatal: true }).decode(raw); }
        }
        if (sequence !== fileSequence) return;
        parsed = csv.parse(text); render();
      } catch (_) { if (sequence === fileSequence) setStatus(msg("format"), true); }
    };
    async function save() {
      if (submit.disabled) return;
      const payload = JSON.stringify({ mode: mode(), revision, stations: parsed.entries.map(({ name, url }) => ({ name, url })) });
      if (csv.bytes(payload) > csv.MAX_BYTES) { setStatus(msg("limit"), true); return; }
      setBusy(true); setStatus(msg("saving"));
      const controller = new AbortController(), timeout = setTimeout(() => controller.abort(), 45000);
      try {
        const response = await fetch("/api/stations/import", { method: "POST", headers: { "Content-Type": "application/json" }, body: payload, signal: controller.signal });
        if (!response.ok) {
          const known = [400, 409, 413, 500, 503].includes(response.status);
          const code = known ? (await response.text()).trim() : response.status === 404 ? "firmware" : "unknown";
          throw Error(["invalid", "conflict", "limit", "busy", "memory", "write", "firmware"].includes(code) ? code : "unknown");
        }
        const result = await response.json(); await refresh(); parsed = null; file.value = "";
        setStatus(msg("success", result));
      } catch (error) {
        try { await refresh(); } catch (_) { /* retain the last reviewed snapshot */ }
        setStatus(msg(error.message.startsWith("Failed") || error.name === "AbortError" ? "unknown" : error.message === "conflict" ? "conflict" : ["invalid", "limit", "busy", "memory", "write", "firmware"].includes(error.message) ? error.message : "unknown"), true);
      } finally { clearTimeout(timeout); setBusy(false); }
    }
    async function download() {
      if (busy) return;
      setBusy(true); setStatus(msg("loading"));
      try {
        await refresh();
        const content = csv.serialize(base), link = make("a"), url = URL.createObjectURL(new Blob([content], { type: "text/tab-separated-values;charset=utf-8" }));
        link.href = url; link.download = "playlist.csv"; document.body.append(link); link.click(); link.remove();
        setTimeout(() => URL.revokeObjectURL(url), 2000); setStatus(msg("exported"));
      } catch (_) { setStatus(msg("exportError"), true); }
      finally { setBusy(false); }
    }
    panel.addEventListener("cancel", event => { if (busy) event.preventDefault(); });
    panel.addEventListener("close", () => { if (!document.querySelector("dialog[open]")) document.body.classList.remove("has-dialog"); }); render();
  }
  U.stationDrawer = (kind, focusId) => {
    if (!U.ready) return;
    U.stationDialog.dataset.dismissOnBackdrop = kind === "editor" ? "false" : "true";
    visible(U.stationDialog.querySelector(".drawer-tabs"), !id("editId").value);
    Object.entries(U.stationPanels).forEach(([key, panel]) => { visible(panel, key === kind); if (panel.tagName === "DETAILS") panel.open = key === kind; });
    U.stationDialog.querySelectorAll("[data-drawer-tab]").forEach(n => n.classList.toggle("active", n.dataset.drawerTab === kind));
    U.stationDialog.querySelectorAll("[data-drawer-tab]").forEach(n => n.setAttribute("aria-pressed", String(n.dataset.drawerTab === kind)));
    id("stationToolsDialogTitle").textContent = focusId === "stationLogoSummary" ? tr("ui.changeLogo", "Logó cseréje") :
      kind === "editor" && id("editId").value ? tr("stations.edit", "Állomás szerkesztése") : tr("ui.addStation", "Állomás hozzáadása");
    openDialog(U.stationDialog);
    id(focusId || (kind === "search" ? "searchName" : "editName"))?.focus();
  };
  function localTabs(root, prefix, label, panels, onSelect) {
    const tabs = make("nav", "system-local-tabs");
    tabs.setAttribute("role", "tablist"); tabs.setAttribute("aria-label", label);
    const buttons = {};
    let active = "";
    const names = () => Object.keys(buttons).filter(key => !buttons[key].hidden);
    function select(name, fromNavigation = false) {
      if (!buttons[name] || buttons[name].hidden) return;
      active = name;
      for (const [key, b] of Object.entries(buttons)) {
        const selected = key === name;
        visible(panels[key][1], selected);
        b.classList.toggle("active", selected);
        b.setAttribute("aria-selected", String(selected)); b.tabIndex = selected ? 0 : -1;
      }
      onSelect?.(name);
      if (fromNavigation) window.scrollTo({ top: 0, behavior: "instant" });
    }
    for (const [name, [title, panel]] of Object.entries(panels)) {
      const b = button(title, "", () => select(name, true));
      b.id = prefix + "Local-" + name; buttons[name] = b;
      b.setAttribute("role", "tab"); b.setAttribute("aria-controls", panel.id);
      panel.setAttribute("role", "tabpanel"); panel.setAttribute("aria-labelledby", b.id);
      b.addEventListener("keydown", e => {
        const keys = names(); let i = keys.indexOf(name);
        if (e.key === "ArrowRight") i = (i + 1) % keys.length;
        else if (e.key === "ArrowLeft") i = (i + keys.length - 1) % keys.length;
        else if (e.key === "Home") i = 0; else if (e.key === "End") i = keys.length - 1; else return;
        e.preventDefault(); select(keys[i], true); buttons[keys[i]].focus({ preventScroll: true });
      });
      tabs.append(b);
    }
    root.querySelector(".page-head").after(tabs);
    return { select, sync(available) {
      for (const [key, b] of Object.entries(buttons)) {
        visible(b, available[key]);
        visible(id("shortcut-" + b.id), available[key]);
        if (!available[key]) visible(panels[key][1], false);
      }
      const keys = names();
      visible(tabs, keys.length > 0);
      if (keys.length) select(keys.includes(active) ? active : keys[0]);
      return keys.length;
    } };
  }
  // The radio starting its responder says nothing about multicast reaching
  // this browser. Check the same per-boot pixel as the Wi-Fi setup page.
  function radioAddressWorks(address, probeId) {
    if (address.origin === location.origin) return Promise.resolve(true);
    if (!/^[0-9a-f]{1,8}$/i.test(probeId || "")) return Promise.resolve(false);
    return new Promise(resolve => {
      const img = new Image();
      const done = ok => { clearTimeout(timer); img.onload = img.onerror = null; resolve(ok); };
      const timer = setTimeout(() => done(false), 3500);
      img.referrerPolicy = "no-referrer";
      img.onload = () => done(img.naturalWidth === 1 && img.naturalHeight === 1);
      img.onerror = () => done(false);
      img.src = new URL("setup/ready.gif?id=" + probeId + "&t=" + Date.now(), address).href;
    });
  }
  function buildHostnameEditor(section) {
    const panel = id("networkName"), form = id("hostnameForm"), input = id("radioHostname");
    const edit = id("editHostname"), link = id("networkNameLink"), feedback = id("hostnameStatus");
    section.appendChild(panel);
    const alias = id("networkAliasLink"), ip = id("networkIpLink"), note = id("networkNameNote");
    let saved = "", busy = false, lookup = 0;
    U.networkName = async wifi => {
      const attempt = ++lookup;
      panel.hidden = !wifi?.defaultHostname;
      alias.hidden = true;
      alias.removeAttribute("href");
      alias.textContent = "";
      if (panel.hidden) return;
      saved = wifi.hostname;
      input.placeholder = wifi.defaultHostname;
      link.textContent = saved;
      link.removeAttribute("href");
      note.textContent = "";
      ip.hidden = !/^\d{1,3}(\.\d{1,3}){3}$/.test(wifi.ip) || wifi.ip === "0.0.0.0" ||
        wifi.ip.split(".").some(v => Number(v) > 255);
      if (!ip.hidden) {
        const address = new URL("http://" + wifi.ip + "/");
        if (location.protocol === "http:" && location.hostname === wifi.ip) address.port = location.port;
        ip.href = address.href;
        ip.textContent = wifi.ip;
      } else ip.removeAttribute("href");
      if (!/^[a-z0-9]([a-z0-9-]{0,29}[a-z0-9])?$/.test(saved)) return;
      note.textContent = tr("wifi.hostnameChecking", "A cím ellenőrzése…");
      // Check the LAN name and mDNS independently. Publish the first verified
      // link immediately and keep it stable if the other one arrives later.
      const name = saved;
      let found = false;
      async function check(suffix) {
        const host = name + suffix;
        let address;
        try { address = new URL("http://" + host + "/"); } catch { return; }
        // A numeric label such as "123" can be parsed as an IPv4 address.
        if (address.hostname !== host || name === "localhost") return;
        const works = await radioAddressWorks(address, wifi.probeId);
        if (!works || attempt !== lookup) return;
        const target = found ? alias : link;
        target.href = address.href;
        target.textContent = suffix === ".local" ? host : address.href;
        target.hidden = false;
        found = true;
        note.textContent = suffix === "." ?
          tr("wifi.hostnameShort", "A .local cím itt nem elérhető. A rövid cím végén a pont is szükséges.") : "";
      }
      await Promise.all([check(""), wifi.mdnsReady && check(".local")]);
      if (attempt !== lookup || found) return;
      // Some routers only resolve the absolute single-label form.
      await check(".");
      if (attempt !== lookup || found) return;
      note.textContent = tr("wifi.hostnamePending", "A név ezen az eszközön nem érhető el. Használd az IP-címet.");
    };
    function editing(open) {
      form.hidden = !open;
      edit.setAttribute("aria-expanded", String(open));
      edit.textContent = open ? tr("action.cancel", "Mégse") : tr("ui.modify", "Módosítás");
      if (open) {
        input.value = saved === input.placeholder ? "" : saved;
        feedback.textContent = "";
        input.focus();
      } else edit.focus();
    }
    edit.onclick = () => editing(form.hidden);
    input.title = tr("wifi.hostnameRules", "Legfeljebb 31 ékezet nélküli betű, szám vagy belső kötőjel.");
    form.onsubmit = async event => {
      event.preventDefault();
      if (busy) return;
      const name = input.value.toLowerCase();
      const submit = form.querySelector("[type=submit]");
      busy = input.disabled = edit.disabled = submit.disabled = true;
      try {
        const response = await fetch("/api/system/hostname", { method: "POST", body: new URLSearchParams({ hostname: name }) });
        if (!response.ok) throw Error();
        const result = await response.json();
        U.networkName({ ...result, defaultHostname: input.placeholder });
        form.hidden = true;
        feedback.textContent = tr("wifi.hostnameSaved", "A hálózati név mentve.");
      } catch {
        feedback.textContent = tr("ui.saveFailed", "A mentés nem sikerült. Próbáld újra.");
      } finally {
        busy = input.disabled = edit.disabled = submit.disabled = false;
        if (form.hidden) editing(false);
      }
    };
  }
  function buildLanguageSelector(section) {
    const panel = id("systemLanguagePanel"), select = id("systemLanguage"), status = id("languageStatus");
    section.appendChild(panel);
    let saved = "", saving = false;
    U.languageConfig = config => {
      const packs = config.availableLanguages;
      panel.hidden = !Array.isArray(packs) || !packs.length;
      if (panel.hidden) return;
      if (!select.options.length) {
        for (const { code, name } of packs) {
          const option = new Option(name, code);
          option.lang = code;
          select.add(option);
        }
      }
      saved = config.language;
      if (!saving) select.value = saved;
      select.disabled = saving || packs.length < 2;
      if (history.state?.returnToLanguage) {
        history.replaceState({ ...history.state, returnToLanguage: false }, "");
        showView("system");
        select.focus();
      }
    };
    select.onchange = async () => {
      if (saving || select.value === saved) return;
      const choice = select.value;
      saving = select.disabled = true;
      status.textContent = tr("save.busy", "Mentés…");
      try {
        const response = await fetch("/api/config/save", { method: "POST", body: new URLSearchParams({ language: choice }) });
        if (!response.ok || (await response.json()).language !== choice) throw Error();
        const url = new URL(location.href);
        url.searchParams.delete("lang");
        history.replaceState({ ...history.state, returnToLanguage: true }, "", url);
        location.reload();
      } catch {
        saving = select.disabled = false;
        select.value = saved;
        status.textContent = tr("ui.saveFailed", "A mentés nem sikerült. Próbáld újra.");
      }
    };
  }
  function hardwareShortcuts() {
    const group = make("section", "integration-hardware");
    group.append(make("h3", "", tr("ui.connectedHardware", "Hardverbeállítások")));
    for (const [view, name, label, icon] of [
      ["display", "led", "LED", "bulb"],
      ["controls", "encoder", tr("ui.encoder", "Forgatógomb"), "adjustments-horizontal"],
      ["controls", "remote", tr("ir.pageTitle", "Távirányító"), "device-remote"]
    ]) {
      const tabId = view + "Local-" + name;
      const link = button(label, icon, () => {
        const tab = id(tabId);
        if (!tab || tab.hidden) return;
        showView(view);
        tab.click();
        tab.focus({ preventScroll: true });
        tab.scrollIntoView({ block: "nearest", inline: "nearest" });
      }, "hardware-shortcut");
      link.id = "shortcut-" + tabId;
      const page = id(view + "Tab").textContent.trim();
      link.setAttribute("aria-label", page + " · " + label);
      link.append(make("small", "muted", page));
      link.insertAdjacentHTML("beforeend", U.icon("chevron-right"));
      visible(link, false);
      group.append(link);
    }
    return group;
  }
  function buildSystem() {
    const root = id("systemView"); root.querySelector(".page-head [data-config-save]")?.remove();
    const sections = {}, panels = {};
    const labels = { overview: ["ui.overview", "Áttekintés"], connections: ["ui.integrations", "Integrációk"], update: ["ui.update", "Szoftverfrissítés"] };
    for (const [name, [key, text]] of Object.entries(labels)) {
      const panel = make("section", "system-section"); panel.id = "systemSection-" + name;
      panels[name] = [tr(key, text), panel]; sections[name] = panel; root.append(panel);
    }
    U.systemTab = localTabs(root, "system", tr("ui.systemSections", "Rendszer nézetei"), panels, name => { U.localTab = name; }).select;
    const oldReboot = id("rebootButton");
    const refreshStatus = id("systemRefreshButton");
    if (refreshStatus) root.querySelector(".page-head").appendChild(refreshStatus);
    const status = document.querySelector(".system-status-panel");
    sections.overview.appendChild(status); status.querySelector(".panel-head").remove();
    status.before(make("h2", "overview-heading", tr("status.title", "Állapot")));
    for (const [name, glyph] of [["statusWifiCard", "wifi"], ["statusMqttCard", "cloud"], ["statusFilesystemCard", "database"]]) {
      const mark = make("span", "metric-icon"); mark.innerHTML = U.icon(glyph); id(name).prepend(mark);
    }
    const wifiState = make("strong"); wifiState.id = "overviewWifiState"; id("statusWifi").before(wifiState);
    visible(id("statusPlaybackCard"), false);
    const technical = make("details", "disclosure technical-details");
    const techSummary = make("summary", "", tr("ui.systemInfo", "Rendszerinformációk")); technical.appendChild(techSummary);
    technical.id = "technicalDetails"; technical.append(id("statusSystemCard"), id("statusPlaybackCard"));
    visible(id("statusPlaybackCard"), true);
    const about = root.querySelector(".status-about-card"); technical.appendChild(about);
    for (const name of ["statusWifiDetail", "statusMqttDetail", "statusFilesystemDetail"]) {
      if (id(name)) technical.appendChild(id(name));
    }
    const versions = make("dl", "version-grid"); versions.innerHTML = '<div><dt>SimpleRadio</dt><dd id="overviewFirmware">—</dd></div><div><dt>' + esc(tr("ui.device", "Eszköz")) + '</dt><dd id="overviewChip">—</dd></div><div><dt>' + esc(tr("ui.uptime", "Futásidő")) + '</dt><dd id="overviewUptime">—</dd></div>'; status.after(versions);
    buildHostnameEditor(sections.overview);
    buildLanguageSelector(sections.overview);
    const serviceButton = (kind, label) => {
      const settings = button(label, "chevron-right", () => U.openConnection(kind));
      settings.setAttribute("aria-haspopup", "dialog");
      settings.setAttribute("aria-controls", "connectionDialog");
      return settings;
    };
    const service = (kind, title, infoId) => {
      const row = make("div", "integration-row");
      row.dataset.integration = kind;
      const name = make("strong", "service-name");
      name.innerHTML = U.icon("broadcast") + '<span>' + esc(title) + '</span>';
      row.appendChild(name);
      const statusText = make("span", "muted"); statusText.id = infoId;
      const settings = serviceButton(kind, tr("ui.settings", "Beállítások"));
      row.append(statusText, settings); return row;
    };
    const shortcuts = make("div", "system-service-shortcuts");
    shortcuts.setAttribute("role", "group");
    shortcuts.setAttribute("aria-label", tr("ui.services", "Kapcsolatok és szolgáltatások"));
    shortcuts.append(serviceButton("mqtt", tr("ui.mqttSettings", "MQTT beállításai")));
    sections.overview.appendChild(shortcuts);
    const overviewTools = make("div", "overview-tools");
    const github = about.querySelector(".status-about-link")?.cloneNode(true);
    if (github) {
      github.className = "overview-github";
      github.innerHTML = U.icon("brand-github") + '<span>GitHub</span>' + U.icon("external-link");
      overviewTools.appendChild(github);
    }
    sections.overview.append(technical, overviewTools);
    oldReboot?.removeAttribute("class"); oldReboot?.classList.add("quiet-button");
    if (oldReboot) {
      oldReboot.innerHTML = U.icon("power") + '<span>' + esc(oldReboot.textContent) + '</span>';
      overviewTools.appendChild(oldReboot);
    }
    const retry = id("streamRetryEnabled").closest(".settings-section");
    const startup = id("autoStart").closest(".settings-section");
    startup.querySelector("h2").textContent = tr("ui.playbackBehavior", "Lejátszás működése");
    startup.querySelector("header small").remove();
    startup.appendChild(retry.querySelector(".settings-fields")); retry.remove();
    id("soundView").querySelector(".settings-column:last-child").append(startup);
    U.connectionDialog = dialog("connectionDialog", "");
    const mqtt = id("mqttSettingsForm");
    U.connectionPanels = { mqtt };
    U.connectionDialog.querySelector(".dialog-body").append(mqtt);
    const connectionStatus = make("p", "connection-save-status"); connectionStatus.id = "connectionSaveStatus";
    connectionStatus.setAttribute("role", "status"); connectionStatus.setAttribute("aria-live", "polite");
    U.connectionDialog.querySelector(".dialog-body").appendChild(connectionStatus);
    const mqttSave = button(tr("ui.saveConnection", "Kapcsolat mentése"), "", () => U.saveConnection("mqtt"), "primary");
    const mqttCancel = button(tr("action.cancel", "Mégse"), "", () => U.connectionDialog.close());
    mqttSave.type = "submit"; mqttSave.onclick = null;
    mqtt.onsubmit = e => { e.preventDefault(); U.saveConnection("mqtt"); };
    const mqttActions = make("div", "button-row"); mqttActions.append(mqttSave, mqttCancel); mqtt.appendChild(mqttActions);
    U.connectionSave = { mqtt: mqttSave };
    U.mqttFields = ["mqttEnabled", "mqttHost", "mqttPort", "mqttUser", "mqttPassword", "mqttRootTopic"];
    U.mqttFields.forEach(name => { id(name).onchange = null; id(name).addEventListener("input", captureConnectionDraft); id(name).addEventListener("change", captureConnectionDraft); });
    U.connectionDialog.addEventListener("close", () => {
      U.connectionKind = ""; U.draft = {}; document.body.classList.remove("has-dialog");
      id("connectionSaveStatus").textContent = "";
      if (configLoaded) applyConfigToUI(currentConfig);
    });
    const connections = sections.connections;
    connections.append(make("h2", "", tr("ui.services", "Kapcsolatok és szolgáltatások")));
    connections.append(service("mqtt", "MQTT", "connectionMqtt"));
    connections.append(hardwareShortcuts());
    connections.append(make("h3", "", tr("ui.artworkSources", "Borítóforrások")),
      make("p", "muted", tr("ui.artworkProviders", "MusicBrainz / Cover Art Archive · iTunes · Deezer · Wikipédia")));
    const ota = root.querySelector(".ota-panel"); sections.update.appendChild(ota);
    const oldSurface = root.querySelector(":scope > .settings-surface"); oldSurface?.remove();
    buildUpdater(ota); U.systemTab(U.localTab);
  }
  function captureConnectionDraft() {
    if (!U.connectionKind) return;
    U.mqttFields.forEach(name => { const n = id(name); U.draft[name] = n.type === "checkbox" ? n.checked : n.value; });
    U.syncConditional();
  }
  U.openConnection = async kind => {
    if (!configLoaded) { try { await loadConfig(); } catch (_) { return; } }
    if (!configLoaded) return;
    showView("system"); U.connectionKind = kind;
    Object.entries(U.connectionPanels).forEach(([key, n]) => visible(n, key === kind));
    id("connectionDialogTitle").textContent = tr("ui.mqttSettings", "MQTT beállításai");
    captureConnectionDraft(); openDialog(U.connectionDialog);
    setTimeout(() => id("mqttHost")?.focus(), 0);
  };
  U.protectsConfig = name => U.ready && !!U.connectionKind && !U.committing && Object.prototype.hasOwnProperty.call(U.draft, name);
  U.configData = data => {
    if (U.committing !== "mqtt") {
      for (const name of U.mqttFields) data[name] = name === "mqttEnabled" ? (currentConfig[name] ? "1" : "0") : String(currentConfig[name] ?? (name === "mqttPort" ? 1883 : name === "mqttRootTopic" ? "simpleradio" : ""));
    }
    return data;
  };
  U.saveConnection = async kind => {
    if (U.connectionSaving) return;
    U.connectionSaving = true; U.connectionSave[kind].disabled = true;
    const status = id("connectionSaveStatus"); status.classList.remove("is-error"); status.textContent = tr("save.busy", "Mentés…");
    try {
      const started = Date.now();
      while (configSaving || sliderGestures.size) {
        if (Date.now() - started > 5000) throw new Error("busy");
        await new Promise(resolve => setTimeout(resolve, 40));
      }
      U.committing = kind;
      const ok = await postConfig();
      if (ok) { U.connectionKind = ""; U.draft = {}; U.connectionDialog.close(); await refreshSystemStatus(); }
      else { status.textContent = tr("ui.saveFailed", "A mentés nem sikerült. Próbáld újra."); status.classList.add("is-error"); }
    } catch (_) { status.textContent = tr("ui.saveFailed", "A mentés nem sikerült. Próbáld újra."); status.classList.add("is-error"); U.saveState("error"); }
    finally { U.committing = ""; U.connectionSaving = false; U.connectionSave[kind].disabled = false; }
  };
  function buildUpdater(ota) {
    const originalWarning = id("otaWarning");
    const details = make("details", "disclosure ota-help"); details.append(make("summary", "", tr("ui.updateHelp", "Tudnivalók a frissítésről")), originalWarning);
    const confirmRow = id("otaConfirm").closest("label"); confirmRow.className = "confirmation-row";
    const checkbox = id("otaConfirm"); const label = make("span", "", tr("ui.updateConfirm", "Megértettem, hogy a frissítés után a rádió újraindul."));
    confirmRow.replaceChildren(checkbox, label);
    const passwordRow = id("otaPassword").closest("label");
    const oldGrid = ota.querySelector(".ota-grid"); oldGrid.remove();
    const picker = make("div", "update-picker");
    addMarkup(picker, '<span id="updateTargetLabel">' + esc(tr("ui.updateTarget", "Mit szeretnél frissíteni?")) + '</span><select id="updateKind" hidden aria-hidden="true"><option value="firmware">' + esc(tr("ui.firmware", "Firmware")) + '</option><option value="filesystem">' + esc(tr("ui.webInterface", "Webfelület")) + '</option></select><p id="updateTargetHelp" class="muted"></p><div class="file-picker"><input id="updateFile" type="file" accept=".bin,application/octet-stream"><label for="updateFile">' + U.icon("upload") + '<span>' + esc(tr("ui.chooseFile", "Válassz .bin fájlt vagy húzd ide")) + '</span></label><div id="updateFileName" aria-live="polite"></div></div>');
    passwordRow.before(picker);
    const kinds = make("div", "update-kinds"); kinds.setAttribute("role", "radiogroup"); kinds.setAttribute("aria-labelledby", "updateTargetLabel");
    U.kindButtons = [];
    for (const [kind, key, text, glyph] of [["firmware", "ui.firmware", "Firmware", "cpu"], ["filesystem", "ui.webInterface", "Webfelület", "browser"]]) {
      const choose = () => { if (id("updateKind").value !== kind) { id("updateKind").value = kind; id("updateKind").dispatchEvent(new Event("change")); } };
      const choice = button(tr(key, text), glyph, choose); choice.dataset.updateKind = kind; choice.setAttribute("role", "radio");
      choice.addEventListener("keydown", e => {
        if (["ArrowLeft", "ArrowRight", "Home", "End"].includes(e.key)) {
          e.preventDefault(); const target = e.key === "Home" ? U.kindButtons[0] : e.key === "End" ? U.kindButtons[1] : U.kindButtons.find(n => n !== choice);
          target.click(); target.focus();
        }
      });
      kinds.appendChild(choice); U.kindButtons.push(choice);
    }
    id("updateKind").after(kinds);
    ota.appendChild(details);
    const submit = button(tr("ui.uploadFirmware", "Firmware feltöltése"), "upload", () => U.upload(), "primary update-submit");
    submit.id = "updateSubmit"; passwordRow.after(confirmRow); confirmRow.after(submit);
    id("otaPassword").placeholder = ""; id("otaPassword").addEventListener("input", U.updateUploadButton);
    const passwordField = make("span", "password-field"), passwordInput = id("otaPassword");
    const passwordCaption = make("span", "", passwordRow.textContent.trim()); passwordCaption.id = "otaPasswordLabel";
    passwordInput.setAttribute("aria-labelledby", passwordCaption.id);
    passwordRow.replaceChildren(passwordCaption, passwordField); passwordField.appendChild(passwordInput);
    const showPassword = button(tr("ui.showPassword", "Jelszó megjelenítése"), "eye", () => {
      const shown = passwordInput.type === "password"; passwordInput.type = shown ? "text" : "password";
      const label = tr(shown ? "ui.hidePassword" : "ui.showPassword", shown ? "Jelszó elrejtése" : "Jelszó megjelenítése");
      showPassword.innerHTML = U.icon(shown ? "eye-off" : "eye"); showPassword.title = label;
      showPassword.setAttribute("aria-label", label); showPassword.setAttribute("aria-pressed", String(shown));
    }, "ui-icon-button password-visibility");
    showPassword.setAttribute("aria-pressed", "false"); passwordField.appendChild(showPassword);
    checkbox.addEventListener("change", U.updateUploadButton);
    id("updateKind").onchange = () => { U.file = null; id("updateFile").value = ""; checkbox.checked = false; U.selectFile(null); };
    id("updateFile").onchange = () => U.selectFile(id("updateFile").files?.[0] || null);
    const drop = picker.querySelector(".file-picker");
    ["dragenter", "dragover"].forEach(type => drop.addEventListener(type, e => { e.preventDefault(); if (!U.otaBusy) drop.classList.add("drag-over"); }));
    ["dragleave", "drop"].forEach(type => drop.addEventListener(type, e => { e.preventDefault(); drop.classList.remove("drag-over"); }));
    drop.addEventListener("drop", e => { if (!U.otaBusy) U.selectFile(e.dataTransfer.files?.[0] || null); });
    id("otaStatus").setAttribute("role", "status"); id("otaStatus").setAttribute("aria-live", "polite");
    U.selectFile(null);
  }
  U.selectFile = file => {
    if (U.otaBusy) return;
    U.file = file; id("otaConfirm").checked = false;
    if (file && !/\.bin$/i.test(file.name)) { U.file = null; setOtaStatus(tr("ui.binOnly", "Válassz .bin fájlt."), "error"); }
    const n = id("updateFileName"); n.replaceChildren();
    if (U.file) {
      const fileLabel = make("span", "selected-file"); fileLabel.innerHTML = U.icon("file") + '<strong>' + esc(U.file.name) + '</strong>';
      n.append(fileLabel, button(tr("ui.removeFile", "Fájl eltávolítása"), "x", () => { id("updateFile").value = ""; U.selectFile(null); }, "ui-icon-button"));
      setOtaStatus(tr("ui.fileChosen", "Fájl kiválasztva."), "");
    }
    pickerFileLabel();
    const fs = id("updateKind").value === "filesystem";
    id("updateTargetHelp").textContent = fs ? tr("ui.dataHelp", "A webfelület cseréje a beállítások, állomások és feltöltött logók megőrzésével.") : tr("ui.firmwareHelp", "A rádió működtetőprogramjának frissítése.");
    if (fs) id("otaWarning").closest("details").open = true;
    if (!file) setOtaStatus(tr("ui.chooseFile", "Válassz .bin fájlt vagy húzd ide"), "");
    U.updateUploadButton();
  };
  function pickerFileLabel() {
    const label = document.querySelector('.file-picker > label > span');
    if (label) label.textContent = U.file ? tr("ui.changeFile", "Másik fájl választása") : tr("ui.chooseFile", "Válassz .bin fájlt vagy húzd ide");
    (U.kindButtons || []).forEach(n => {
      const active = n.dataset.updateKind === id("updateKind").value;
      n.setAttribute("aria-checked", String(active)); n.tabIndex = active ? 0 : -1;
    });
  }
  U.updateUploadButton = () => {
    const b = id("updateSubmit"); if (!b) return;
    b.disabled = U.otaBusy || !U.file || !id("otaConfirm").checked || !id("otaPassword").value;
    const label = id("updateKind").value === "filesystem" ? tr("ui.uploadData", "Webfelület feltöltése") : tr("ui.uploadFirmware", "Firmware feltöltése");
    b.innerHTML = U.icon(U.otaBusy ? "refresh" : "upload") + "<span>" + esc(label) + "</span>";
    b.setAttribute("aria-label", label); b.title = label;
  };
  U.upload = () => { if (!U.otaBusy && U.file) uploadOtaFile(id("updateKind").value, U.file); };
  U.otaStatus = state => {
    if (!U.ready) return; U.otaBusy = state === "busy";
    ["updateKind", "updateFile", "otaPassword", "otaConfirm"].forEach(name => { id(name).disabled = U.otaBusy; });
    (U.kindButtons || []).forEach(n => { n.disabled = U.otaBusy; });
    visible(document.querySelector(".ota-progress"), U.otaBusy);
    visible(id("otaStatus"), ["busy", "ok", "error"].includes(state)); U.updateUploadButton();
  };
  U.saveState = state => {
    U.lastSaveState = state;
    if (!U.ready) return;
    document.querySelectorAll(".config-save-status").forEach(n => {
      const error = state === "error"; n.classList.toggle("is-error", error);
      const busy = state === "busy", pending = state === "pending";
      n.classList.toggle("is-pending", busy || pending);
      n.classList.toggle("is-saving", busy);
      n.setAttribute("aria-busy", String(busy));
      const label = error ? tr("ui.saveFailed", "A mentés nem sikerült. Próbáld újra.") : busy ? tr("save.busy", "Mentés…") : pending ? tr("save.pending", "Még nincs elmentve") : tr("ui.allSaved", "Minden módosítás mentve");
      n.innerHTML = U.icon(error ? "circle-x" : busy ? "loader-2" : pending ? "pencil" : "circle-check") + '<span>' + esc(label) + '</span>';
    });
  };
  function buildInputSettings(encoder) {
    const root = id("controlsView");
    const touch = make("section", "input-section"); touch.id = "touchSettings";
    const feedback = make("p", "muted"); feedback.setAttribute("role", "status");
    const replay = button(tr("ui.replayGuide", "Útmutató megjelenítése a rádión"), "device-desktop", async () => {
      replay.disabled = true; feedback.textContent = "";
      try {
        const response = await fetch("/api/display/touch-guide", { method: "POST" });
        if (!response.ok) throw new Error(String(response.status));
        feedback.textContent = tr("ui.guideQueued", "Az útmutató a rádió lejátszóján jelenik meg.");
      } catch (_) {
        feedback.textContent = tr("ui.guideFailed", "Az útmutatót nem sikerült megnyitni. Próbáld újra.");
      } finally { replay.disabled = false; }
    });
    const gestures = make("div", "touch-gestures");
    const single = make("div"), pair = make("div");
    single.append(make("strong", "", tr("ui.oneFinger", "Egy ujjal")), make("p", "", tr("ui.touchHelp", "Húzd fel vagy le az ujjad a lejátszón a hangerőhöz.")));
    pair.append(make("strong", "", tr("ui.twoFingers", "Két ujjal")), make("p", "", tr("ui.pairHelp", "Koppints két ujjal a némításhoz vagy a hang visszaállításához.")));
    gestures.append(single, pair);
    touch.append(id("touchTiming"), gestures, replay, feedback);
    const knob = make("section", "input-section"); knob.id = "encoderSettings";
    encoder.querySelector(".setting-copy").append(id("encoderHardwareBadge"));
    encoder.querySelector(".settings-section-head").remove(); knob.append(encoder);
    const remote = id("irView");
    const empty = make("p", "muted", tr("ui.noInputs", "Ezen a rádión a webes lejátszóval vezérelhető a lejátszás."));
    root.querySelector(".settings-surface").replaceWith(touch, knob, remote, empty);
    const tabs = localTabs(root, "controls", tr("ui.controls", "Kezelőszervek"), {
      touch: [tr("ui.touch", "Érintés"), touch],
      encoder: [tr("ui.encoder", "Forgatógomb"), knob],
      remote: [tr("ir.pageTitle", "Távirányító"), remote]
    });
    U.controlsTab = tabs.select;
    U.syncInputs = () => {
      visible(pair, !!hardwareCapabilities.touch?.twoFingerGestures);
      const count = tabs.sync({
        touch: !!hardwareCapabilities.touchControls,
        encoder: !!(hardwareCapabilities.encoder1?.available || hardwareCapabilities.encoder2?.available),
        remote: !!hardwareCapabilities.ir?.available
      });
      visible(empty, !count);
    };
    U.syncInputs();
  }
  // Build before initSliderControls so the graphic sliders use the same
  // preview, release, keyboard and reconnect handling as volume and balance.
  U.prepareEqualizer = () => {
    const classic = id("soundEqLow").closest(".settings-section");
    const area = make("section", "eq-area");
    area.id = "equalizerPanel";
    classic.before(area);
    const title = make("header", "eq-heading");
    const heading = make("h2", "", tr("eq.title", "Hangszínszabályzó"));
    const switcher = make("div", "brightness-selector");
    switcher.id = "eqMode"; switcher.setAttribute("role", "radiogroup");
    switcher.setAttribute("aria-label", heading.textContent);
    const advanced = make("div", "graphic-eq");
    advanced.id = "graphicEq";
    const reset = id("soundView").querySelector('[onclick="resetTone()"]');
    reset.className = "quiet-button eq-reset";
    reset.textContent = tr("eq.reset", "Alaphelyzet");
    const tools = make("div", "eq-tools");
    tools.append(switcher, reset); title.append(heading, tools);
    area.append(title, classic, advanced);
    classic.querySelector("header").remove();
    const plot = make("div", "eq-plot");
    const scale = make("div", "eq-scale");
    scale.setAttribute("aria-hidden", "true");
    for (const mark of ["dB", "+12", "+6", "0", "−6", "−12", "Hz"]) scale.append(make("span", "", mark));
    plot.append(scale);
    const frequencies = [31.25, 62.5, 125, 250, 500, 1000, 2000, 4000, 8000, 16000];
    const fields = frequencies.map((hz, index) => {
      const col = make("label", "eq-band");
      const value = make("strong"), rail = make("span", "eq-rail");
      const input = make("input");
      input.type = "range"; input.min = -12; input.max = 12; input.step = 1; input.value = 0;
      input.id = "soundBand" + index; input.dataset.band = index;
      input.setAttribute("aria-orientation", "vertical");
      input.setAttribute("aria-label", hz + " Hz");
      playerSliderFields[input.id] = "eqBands";
      input.addEventListener("input", () => {
        paint(); sendPlayerControls({ eqBands: U.eqValues() }, true);
      });
      input.addEventListener("dblclick", () => {
        input.value = 0; paint(); commitCurve();
      });
      rail.append(make("span", "eq-bar"), input);
      col.append(value, rail, make("span", "eq-frequency", hz < 1000 ? String(Math.round(hz)) : hz / 1000 + "k"));
      plot.append(col);
      return { input, col, value };
    });
    U.eqValues = () => fields.map(f => Number(f.input.value));
    const factory = [
      [tr("eq.flat", "Semleges"), [0,0,0,0,0,0,0,0,0,0]],
      ["Pop",   [-1,1,2,3,2,0,-1,1,2,2]],
      ["Rock",  [4,3,2,0,-2,-1,2,3,4,3]],
      ["Dance", [5,4,2,0,-2,0,1,3,4,2]],
      ["Jazz",  [2,2,1,0,-1,1,2,2,1,2]],
      [tr("eq.classical", "Klasszikus"), [2,1,0,0,-1,-1,0,1,2,3]],
      [tr("eq.voice", "Beszéd"), [-7,-5,-3,-1,2,3,4,2,0,-2]],
      [tr("eq.bass", "Mélykiemelés"), [5,5,4,2,0,0,0,0,0,0]]
    ];
    const sounds = make("div", "eq-sounds");
    const presets = make("div", "eq-presets");
    const personal = make("div", "eq-presets");
    const note = make("p", "eq-note");
    note.setAttribute("role", "status");
    let stored = [], presetButtons = [], lastSaved, selectedName = "", editing = "", saving = false;
    function paint() {
      const curve = U.eqValues();
      fields.forEach(({input, col, value}, i) => {
        const n = curve[i];
        value.textContent = n > 0 ? "+" + n : String(n);
        col.style.setProperty("--level", (n + 12) / 24 * 100 + "%");
        input.setAttribute("aria-valuetext", dbLabel(n));
      });
      const same = row => row.bands.every((n, i) => n === curve[i]);
      const match = presetButtons.find(row => row.custom && row.name === selectedName && same(row)) ||
                    presetButtons.find(row => same(row));
      for (const row of presetButtons) row.control.setAttribute("aria-pressed", String(match === row));
    }
    function commitCurve() {
      // Mark the whole preset dirty so a late preview cannot undo a preset.
      for (const {input} of fields) sliderDirty.set(input.id, { value: input.value, revision: ++sliderRevision });
      delete playerPreviewPending.eqBands;
      flushReleasedSliders();
    }
    function preset(name, bands, custom) {
      const control = button(name, "", () => {
        selectedName = custom ? name : "";
        fields.forEach((f,i) => { f.input.value = bands[i]; });
        paint(); commitCurve();
      }, "eq-preset");
      control.setAttribute("data-user-content", "");
      const bars = make("span", "eq-mini"); bars.setAttribute("aria-hidden", "true");
      for (const db of bands) {
        const bar = make("i"); bar.style.height = (db + 12) / 24 * 100 + "%"; bars.append(bar);
      }
      control.prepend(bars);
      presetButtons.push({ name, bands, control, custom });
      return control;
    }
    for (const [name, bands] of factory) presets.append(preset(name, bands, false));
    const edit = make("form", "eq-editor");
    edit.id = "eqEditor"; edit.hidden = true;
    const nameField = make("input"); nameField.id = "eqName"; nameField.type = "text";
    nameField.maxLength = 24; nameField.required = true; nameField.autocomplete = "off";
    nameField.placeholder = tr("eq.name", "Hangzás neve"); nameField.setAttribute("aria-label", nameField.placeholder);
    const save = button(tr("eq.save", "Mentés"), "", null, "primary"); save.type = "submit";
    const cancel = button(tr("action.cancel", "Mégse"), "", () => closeEdit());
    const add = button(tr("eq.saveAs", "Mentés másként"), "plus", () => beginEdit(""));
    const drop = button(tr("eq.delete", "Törlés"), "", () => {
      if (editing && window.confirm(tr("eq.deleteConfirm", "Törlöd ezt a hangzást?") + " " + editing))
        storeList(stored.filter(p => p.name !== editing), "");
    }, "danger");
    edit.append(nameField, save, cancel, drop);
    function closeEdit() {
      editing = ""; edit.hidden = true; note.textContent = "";
      add.hidden = stored.length >= 10;
    }
    function beginEdit(name) {
      if (saving) return;
      editing = name; nameField.value = name;
      const label = name ? tr("eq.replace", "Felülírás") : tr("eq.save", "Mentés");
      save.textContent = label; save.title = label; save.setAttribute("aria-label", label);
      drop.hidden = !name; add.hidden = true; note.textContent = "";
      edit.hidden = false; nameField.focus(); nameField.select();
    }
    async function storeList(rows, name) {
      if (saving || configSaving || sliderGestures.size) {
        note.textContent = tr("eq.retry", "Várd meg a mentést, majd próbáld újra."); return;
      }
      saving = save.disabled = drop.disabled = cancel.disabled = true;
      const encoded = JSON.stringify(rows);
      try {
        const ok = await postConfig({eqPresets: encoded});
        if (!ok || currentConfig.eqPresets !== encoded) {
          note.textContent = tr("ui.saveFailed", "A mentés nem sikerült. Próbáld újra."); return;
        }
        selectedName = name; closeEdit(); paint();
        note.textContent = name ? tr("eq.saved", "Hangzás mentve a rádióra.") : tr("eq.deleted", "Hangzás törölve.");
      } finally { saving = save.disabled = drop.disabled = cancel.disabled = false; }
    }
    edit.onsubmit = event => {
      event.preventDefault();
      const name = nameField.value.trim();
      if (!name || stored.some(row => row.name !== editing && row.name.toLowerCase() === name.toLowerCase())) {
        note.textContent = tr("eq.unique", "Adj meg egy másik nevet."); return;
      }
      const next = {name, bands: U.eqValues()};
      if (editing && !window.confirm(tr("eq.replaceConfirm", "Lecseréled az elmentett hangzást a jelenlegi beállításokra?") + " " + editing)) return;
      storeList(editing ? stored.map(p => p.name === editing ? next : p) : [...stored, next], name);
    };
    edit.addEventListener("keydown", event => { if (event.key === "Escape" && !saving) closeEdit(); });
    const mine = make("div", "eq-mine");
    mine.append(make("h3", "", tr("eq.mine", "Saját hangzások")), personal, edit, add, note);
    sounds.append(make("h3", "", tr("eq.presets", "Hangzások")), presets, mine);
    advanced.append(plot, sounds);
    U.eqConfig = config => {
      visible(mine, typeof config.eqPresets === "string");
      if (lastSaved === config.eqPresets) return;
      lastSaved = config.eqPresets;
      try { stored = JSON.parse(lastSaved); } catch { stored = []; }
      if (!Array.isArray(stored)) stored = [];
      stored = stored.filter(p => p && typeof p.name === "string" && Array.isArray(p.bands) && p.bands.length === 10);
      presetButtons = presetButtons.filter(p => !p.custom);
      personal.replaceChildren();
      for (const p of stored) {
        const row = make("div", "eq-custom");
        const modify = button(tr("eq.edit", "Módosítás") + " · " + p.name, "pencil", () => beginEdit(p.name), "ui-icon-button");
        modify.querySelector("span").className = "visually-hidden";
        row.append(preset(p.name, p.bands, true), modify);
        personal.append(row);
      }
      if (!saving) closeEdit();
      paint();
    };
    let graphic = false;
    function showMode(on, supported) {
      graphic = on;
      visible(switcher, supported); visible(classic, !on); visible(advanced, on);
      for (const input of switcher.querySelectorAll("input")) input.checked = (input.value === "10") === on;
    }
    for (const [n, label] of [[10, tr("eq.ten", "10 sáv")], [3, tr("eq.three", "3 sáv")]]) {
      const option = make("label"), radio = make("input", "visually-hidden");
      radio.type = "radio"; radio.name = "eqMode"; radio.value = n;
      radio.onchange = () => {
        const on = n === 10;
        if (sliderGestures.size || !sendCommand({eqGraphic:on, persist:true})) { showMode(graphic, true); return; }
        showMode(on, true);
      };
      option.append(radio, make("span", "", label)); switcher.append(option);
    }
    U.eqState = state => {
      const supported = Array.isArray(state.eqBands) && state.eqBands.length === 10;
      if (fields.some(f => sliderIsProtected(f.input.id))) return;
      showMode(supported && !!state.eqGraphic, supported);
      if (supported && state.eqBands.some((n, i) => Number(fields[i].input.value) !== n)) {
        fields.forEach((f, i) => { f.input.value = state.eqBands[i]; });
        paint();
      }
    };
    U.resetGraphicEq = () => {
      if (!graphic) return false;
      fields.forEach(f => { f.input.value = 0; }); selectedName = "";
      paint(); commitCurve(); return true;
    };
    showMode(false, false); paint();
  };

  function settingsPanel(root, name, ...nodes) {
    const panel = make("section", "settings-page");
    panel.id = name;
    panel.append(...nodes);
    root.append(panel);
    return panel;
  }
  function buildSoundPages() {
    const root = id("soundView");
    const eq = id("equalizerPanel");
    const output = id("channelSelector").closest(".settings-section");
    const curve = id("volumeCurve").closest(".settings-section");
    const playback = id("autoStart").closest(".settings-section");
    root.append(eq);
    localTabs(root, "sound", id("soundTab").textContent, {
      tone: [tr("eq.tab", "Hangszín"), eq],
      output: [tr("sound.output", "Hangkimenet"), settingsPanel(root, "audioOutputPage", output, curve)],
      playback: [tr("eq.playback", "Lejátszás"), settingsPanel(root, "playbackPage", playback)]
    }, key => { if (key === "output") requestAnimationFrame(drawVolumeCurvePreview); }).select("tone");
    root.querySelector(".settings-surface").remove();
  }
  function buildSettings() {
    const encoder = id("encoderHardwarePanel");
    encoder.append(id("encoderVolumePanel"), id("encoderStationPanel"));
    buildInputSettings(encoder);
    for (const page of ["display", "controls", "sound"]) {
      const head = document.querySelector("#" + page + "View .page-head");
      head.querySelector("[data-config-save]")?.remove();
      const status = make("button", "config-save-status", tr("ui.allSaved", "Minden módosítás mentve"));
      status.type = "button"; status.setAttribute("aria-live", "polite");
      status.onclick = () => { if (U.lastSaveState === "error") saveConfigNow(); }; head.appendChild(status);
    }
    buildSoundPages();
    const timeZone = id("timeZone").closest("label");
    const autoBrightness = id("autoBrightness");
    const brightnessSection = autoBrightness.closest(".settings-section");
    brightnessSection.appendChild(timeZone);
    autoBrightness.closest("label").hidden = true;
    const brightnessHead = brightnessSection.querySelector("header");
    brightnessHead.querySelector("h2").textContent = tr("ui.brightness", "Fényerő");
    brightnessHead.classList.add("brightness-head");
    const modes = make("div", "brightness-selector");
    modes.setAttribute("role", "radiogroup");
    modes.setAttribute("aria-label", tr("ui.brightnessMode", "Fényerő módja"));
    for (const [value, icon, key, label] of [[false, "adjustments-horizontal", "ui.manual", "Kézi"], [true, "clock", "ui.scheduled", "Időzített"]]) {
      const choice = make("label");
      const input = make("input", "visually-hidden");
      input.type = "radio"; input.name = "brightnessMode"; input.value = String(value);
      input.onchange = () => {
        autoBrightness.checked = value;
        autoBrightness.dispatchEvent(new Event("change", { bubbles: true }));
      };
      const face = make("span");
      face.innerHTML = U.icon(icon);
      face.append(tr(key, label));
      choice.append(input, face); modes.appendChild(choice);
    }
    brightnessHead.appendChild(modes);
    const locationForm = id("solarLocationForm");
    locationForm.oninput = () => { locationForm.dataset.editing = "1"; };
    locationForm.onsubmit = async event => {
      event.preventDefault();
      const saved = await postConfig({
        solarLatitudeE2: String(Math.round(id("solarLatitude").valueAsNumber * 100)),
        solarLongitudeE2: String(Math.round(id("solarLongitude").valueAsNumber * 100))
      });
      if (saved && !locationForm.dataset.editing) {
        id("solarLocation").open = false;
        id("solarLocation").querySelector("summary").focus();
      }
    };
    id("channelSelector").addEventListener("change", U.syncConditional);
    const appearance = make("section", "settings-section appearance-settings");
    appearance.append(make("h2", "", tr("ui.colors", "Színek")), make("small", "theme-help", tr("ui.sharedTheme", "Az LCD és a webfelület közös színei.")), id("themeAccent").closest("label"), id("themeCustomColorField"), id("displayInvert").closest("label"));
    for (const [time, level, key, fallback] of [["dayStartTime", "dayBrightness", "ui.day", "Nappali"], ["nightStartTime", "nightBrightness", "ui.night", "Éjszakai"]]) {
      const clockRow = id(time).closest("label"), levelRow = id(level).closest("label");
      const row = make("div", "schedule-row"); clockRow.before(row); row.append(clockRow, levelRow);
      clockRow.querySelector("span").textContent = tr(key, fallback);
      const sunLabel = time === "dayStartTime" ? tr("display.sunrise", "Napkeltekor") : tr("display.sunset", "Napnyugtakor");
      const marker = make("small", "solar-event", sunLabel);
      marker.hidden = true; id(time).after(marker);
      levelRow.querySelector("span").classList.add("visually-hidden");
    }
    const artworkSection = id("displayArtworkMode").closest(".settings-section");
    const footerSection = id("displayFooterMode").closest(".settings-section");
    artworkSection.querySelector("h2").textContent = tr("ui.playerView", "Lejátszónézet");
    [...footerSection.children].filter(n => n.tagName !== "HEADER").forEach(n => artworkSection.appendChild(n));
    footerSection.remove();
    const preview = make("div", "layout-preview");
    preview.innerHTML = '<small id="layoutPreviewLabel">' + esc(tr("ui.preview", "Elrendezési előnézet")) + '</small>' +
      '<div id="layoutPreviewScreen" class="lcd-preview" role="img" aria-labelledby="layoutPreviewLabel layoutPreviewMode">' +
      '<div id="layoutPreviewArt" class="preview-art" aria-hidden="true"></div>' +
      '<div id="layoutPreviewInfo" class="preview-info" data-user-content><strong id="layoutPreviewTitle" class="preview-title"></strong><span id="layoutPreviewArtist" class="preview-artist"></span><span id="layoutPreviewGuest" class="preview-guest" hidden></span></div>' +
      '<svg id="layoutPreviewFooter" class="preview-footer" viewBox="0 242 480 78" aria-hidden="true"></svg></div>' +
      '<span id="layoutPreviewMode" class="visually-hidden"></span>';
    // Reuse displayed artwork. The meter runs entirely in the browser.
    preview.setAttribute("data-user-content", "");
    id("displayView").addEventListener("input", () => U.updateLayoutPreview());
    id("displayView").addEventListener("change", () => U.updateLayoutPreview());
    const standby = id("displayIdleEnabled").closest(".settings-section");
    const standbyToggle = id("displayIdleEnabled").closest("label");
    standbyToggle.classList.add("section-enable"); standbyToggle.querySelector(".setting-copy").classList.add("visually-hidden");
    standby.querySelector("header").classList.add("has-section-enable");
    standby.querySelector("header").appendChild(standbyToggle);
    const display = id("displayView");
    const settings = make("div", "display-options");
    settings.append(artworkSection, appearance);
    U.displayTabs = localTabs(display, "display", id("displayTab").textContent, {
      player: [tr("eq.player", "Lejátszó"), settingsPanel(display, "playerAppearancePage", preview, settings)],
      lights: [tr("ui.brightness", "Fényerő"), settingsPanel(display, "lightsPage", brightnessSection)],
      led: ["LED", id("frontLedPanel")],
      standby: [tr("eq.standby", "Készenlét"), settingsPanel(display, "standbyPage", standby)]
    });
    U.displayTabs.select("player");
    display.querySelector(".settings-surface").remove();
    ["brightness", "dayBrightness", "nightBrightness"].forEach(name => id(name).closest("label").classList.add("brightness-control"));
    for (const [source, target] of [["encoderLongPressMs", "encoderLongPressSeconds"], ["encoderAutoPlayMs", "encoderAutoPlaySeconds"], ["streamRetryMs", "streamRetrySeconds"]]) {
      const input = id(source); input.hidden = true;
      const display = make("input"); display.type = "number"; display.id = target; display.min = Number(input.min || 0) / 1000; display.max = Number(input.max || 60000) / 1000; display.step = String(Number(input.step || 1) / 1000);
      const label = input.closest("label"); label.htmlFor = target;
      const group = make("span", "setting-number"); const suffix = make("span", "input-unit", tr("ui.seconds", "másodperc")); group.append(display, suffix); input.after(group);
      display.onchange = () => { const seconds = Number(display.value); if (display.value === "" || !Number.isFinite(seconds) || !display.reportValidity()) return; input.value = String(Math.round(seconds * 1000)); saveConfigNow(); };
      U.secondFields = U.secondFields || []; U.secondFields.push([source, target]);
    }
    document.querySelectorAll("#displayView select,#displayView input[type=checkbox],#encoderAutoPlayStation,#streamRetryEnabled,#mqttEnabled").forEach(n => n.addEventListener("change", U.syncConditional));
  }
  // Only explicit credits belong on the third line. Keep "with" in song
  // titles and keep recording versions next to the title, as on the LCD.
  function splitPlayerCredit(value) {
    const marker = /(?:\s|[([]\s*)(?:featuring|feat\.?|ft\.?)\s+/i.exec(value);
    if (!marker) return null;
    const main = value.slice(0, marker.index).trim();
    let rest = value.slice(marker.index + marker[0].length).trim(), tail = "";
    if (!main || !rest) return null;
    const open = marker[0][0];
    if (open === "(" || open === "[") {
      const end = rest.indexOf(open === "(" ? ")" : "]");
      if (end < 0 || /[()[\]]/.test(rest.slice(0, end))) return null;
      tail = rest.slice(end + 1).trim();
      rest = rest.slice(0, end).trim();
    }
    const version = rest.search(/[([]|\s[-–—]\s(?=.*\b(?:remix|mix|edit|version|live|acoustic|demo|instrumental|karaoke|cover|tribute|extended|remaster(?:ed)?|sped|slowed|dub|mono|stereo|session|unplugged)\b)/i);
    const name = version < 0 ? rest : rest.slice(0, version).trim();
    if (!name) return null;
    const suffix = version < 0 ? "" : rest.slice(version).trim();
    return { main: [main, suffix, tail].filter(Boolean).join(" "), guest: "feat. " + name };
  }

  function playerCaption(title, artist) {
    const song = splitPlayerCredit(title);
    if (song) return { title: song.main, artist, guest: song.guest };
    const byline = splitPlayerCredit(artist);
    if (byline) return { title, artist: byline.main, guest: byline.guest };
    return { title, artist, guest: "" };
  }

  // Measure only when the text or the available width changes. A long
  // title can still grow vertically after one step down in type size.
  let lastHeading, lastWidth;
  function fitPlayerTitle() {
    const heading = id("current-station");
    const width = heading.clientWidth;
    if (!width || (lastHeading === heading.textContent && lastWidth === width)) return;
    lastHeading = heading.textContent;
    lastWidth = width;
    heading.style.removeProperty("font-size");
    const computed = getComputedStyle(heading);
    if (heading.scrollHeight > 2 * parseFloat(computed.lineHeight) + 1) {
      heading.style.fontSize = Math.max(20, Math.round(parseFloat(computed.fontSize) * .84)) + "px";
    }
  }

  function buildPlayer() {
    const wave = U.icon("radio-wave", "0 0 11.26 6.9");
    document.querySelector(".brand-name").insertAdjacentHTML("afterbegin", wave);
    document.querySelectorAll(".led-logo-sample").forEach(node => node.insertAdjacentHTML("afterbegin", wave));
    document.querySelector(".app-footer a").insertAdjacentHTML("afterbegin", wave);
    const copy = document.querySelector(".now-copy");
    const controls = make("div", "player-controls");
    const transport = copy.querySelector(".transport"), rail = copy.querySelector(".volume-rail");
    transport.before(controls); controls.append(transport, rail);
    const header = document.querySelector(".topbar");
    const volumePanel = make("div", "header-volume-panel");
    volumePanel.id = "headerVolumePanel";
    const launcher = button(tr("player.volume", "Hangerő"), "volume", () => toggleVolume(volumePanel.hidden), "ui-icon-button");
    launcher.id = "headerVolumeButton";
    launcher.setAttribute("aria-controls", volumePanel.id);
    launcher.setAttribute("aria-expanded", "false");
    const volumeMenu = make("div", "header-volume");
    volumeMenu.append(launcher, volumePanel);
    header.querySelector(".top-actions").appendChild(volumeMenu);
    volumePanel.hidden = true;
    const railSpace = make("div", "volume-space");
    const percent = id("volValue");
    percent.addEventListener("focus", () => percent.select());
    percent.addEventListener("input", () => { U.editingVolume = true; });
    percent.addEventListener("blur", () => {
      const level = numberValue("volume", 0);
      const next = Number(percent.value);
      const commit = U.editingVolume && percent.validity.valid && next !== level;
      U.editingVolume = false;
      percent.value = String(commit ? next : level);
      if (commit) setVolume(next);
    });
    percent.addEventListener("keydown", event => {
      if (event.key === "Enter") {
        event.preventDefault();
        if (percent.reportValidity()) percent.blur();
      } else if (event.key === "Escape") {
        U.editingVolume = false;
        percent.blur();
      }
    });
    function toggleVolume(open) {
      if (open === !volumePanel.hidden) return;
      if (document.activeElement === percent) percent.blur();
      if (open) {
        rail.replaceWith(railSpace); volumePanel.appendChild(rail);
      } else {
        railSpace.replaceWith(rail);
      }
      volumePanel.hidden = !open;
      trackPopup(launcher, volumePanel, open, 12, () => toggleVolume(false));
      launcher.setAttribute("aria-expanded", String(open));
      if (open) id("volume").focus({ preventScroll: true });
    }
    U.closeVolume = () => toggleVolume(false);
    volumeMenu.addEventListener("keydown", e => {
      if (e.key === "Escape") { toggleVolume(false); launcher.focus(); }
    });
    document.addEventListener("pointerdown", e => { if (!volumePanel.hidden && !volumeMenu.contains(e.target)) toggleVolume(false); });
    document.addEventListener("focusin", e => { if (!volumePanel.hidden && !volumeMenu.contains(e.target)) toggleVolume(false); });
    let observer;
    function watchTransport() {
      observer?.disconnect();
      observer = new IntersectionObserver(([entry]) => {
        const visible = entry.isIntersecting && entry.intersectionRatio >= .99;
        document.body.classList.toggle("main-transport-visible", visible);
        if (visible && !volumePanel.hidden) toggleVolume(false);
      }, { rootMargin: "-" + header.offsetHeight + "px 0px 0px", threshold: [0, .99, 1] });
      observer.observe(transport);
    }
    if ("IntersectionObserver" in window) {
      watchTransport();
      if ("ResizeObserver" in window) new ResizeObserver(watchTransport).observe(header);
      else window.addEventListener("resize", watchTransport);
    }
    id("headerTransport").setAttribute("aria-label", tr("ui.playbackControls", "Lejátszásvezérlés"));
    const metadata = make("div", "player-metadata"), detail = make("div", "player-detail");
    const station = make("small", "player-station-name"); station.id = "playerStationName"; station.setAttribute("data-user-content", "");
    const artist = make("p", "player-artist"); artist.id = "playerArtist"; artist.setAttribute("data-user-content", "");
    const guest = make("p", "player-guest"); guest.id = "playerGuest"; guest.setAttribute("data-user-content", ""); guest.hidden = true;
    const title = id("current-station"); title.setAttribute("data-user-content", "");
    copy.prepend(metadata); metadata.append(station, title, detail); detail.append(artist, guest, id("meta"));
    if ("ResizeObserver" in window) new ResizeObserver(fitPlayerTitle).observe(metadata);
    else window.addEventListener("resize", fitPlayerTitle);
    document.fonts?.ready.then(() => { lastWidth = 0; fitPlayerTitle(); });
    const volume = document.querySelector(".volume-label");
    U.muteButton = button(tr("ui.mute", "Némítás"), "volume", () => U.toggleMute(), "mute-button");
    volume.replaceWith(U.muteButton);
    const range = id("volume"), pattern = make("span", "volume-pattern"); pattern.setAttribute("aria-hidden", "true");
    U.volumePills = signatureShape.map(height => { const bar = make("span", "volume-pill"); bar.style.height = Math.round(height / 248 * 100) + "%"; pattern.appendChild(bar); return bar; });
    const field = make("span", "signature-volume"); range.before(field); field.append(pattern, range);
    range.setAttribute("aria-label", tr("player.volume", "Hangerő"));
    const tooltip = make("output", "volume-tooltip"); tooltip.hidden = true;
    tooltip.setAttribute("aria-hidden", "true"); field.appendChild(tooltip);
    const hideVolumeHint = () => {
      tooltip.hidden = true;
      field.classList.remove("is-previewing");
      U.volumePills.forEach(bar => bar.style.removeProperty("--hover-fill"));
    };
    const showVolumeHint = event => {
      if (event.pointerType === "touch") { hideVolumeHint(); return; }
      const bounds = range.getBoundingClientRect();
      if (!bounds.width) return;
      const fraction = Math.max(0, Math.min(1, (event.clientX - bounds.left) / bounds.width));
      tooltip.textContent = Math.round(fraction * 100) + "%";
      tooltip.style.setProperty("--hover-position", fraction * 100 + "%");
      tooltip.hidden = false;
      U.volumePills.forEach((bar, index) => bar.style.setProperty("--hover-fill", Math.max(0, Math.min(100, (fraction * U.volumePills.length - index) * 100)) + "%"));
      field.classList.add("is-previewing");
    };
    range.addEventListener("pointerenter", showVolumeHint);
    range.addEventListener("pointermove", showVolumeHint);
    range.addEventListener("pointerleave", hideVolumeHint);
    range.addEventListener("pointercancel", hideVolumeHint);
    range.addEventListener("blur", hideVolumeHint);
    U.restoreVolume = 15;
    try { const saved = Number(localStorage.getItem("simpleradio.lastAudibleVolume")); if (saved > 0 && saved <= 100) U.restoreVolume = saved; } catch (_) {}
  }
  U.volume = value => {
    if (!U.ready || !U.muteButton) return;
    const level = Math.max(0, Math.min(100, Number(value) || 0));
    if (level > 0 && level !== U.restoreVolume) {
      U.restoreVolume = level;
      try { localStorage.setItem("simpleradio.lastAudibleVolume", String(level)); } catch (_) {}
    }
    const muted = level === 0;
    id("volume").setAttribute("aria-valuetext", muted ? tr("ui.muted", "Némítva") : level + "%");
    if (!U.editingVolume && id("volValue").value !== String(level)) id("volValue").value = String(level);
    if (U.shownVolume === level) return; U.shownVolume = level;
    const label = muted ? tr("ui.unmute", "Némítás feloldása") : tr("ui.mute", "Némítás");
    U.muteButton.innerHTML = U.icon(muted ? "volume-off" : "volume") +
      "<span>" + esc(muted ? tr("ui.muted", "Némítva") : tr("player.volume", "Hangerő")) + "</span>";
    const launcher = id("headerVolumeButton");
    if (launcher) launcher.innerHTML = U.icon(muted ? "volume-off" : "volume");
    U.muteButton.setAttribute("aria-label", label); U.muteButton.title = label;
    U.muteButton.setAttribute("aria-pressed", String(muted));
    document.querySelector(".volume-rail").classList.toggle("is-muted", muted);
    U.volumePills.forEach((bar, index) => bar.style.setProperty("--fill", Math.max(0, Math.min(100, (level * 24 / 100 - index) * 100)) + "%"));
  };
  U.toggleMute = () => {
    if (!U.ready) return;
    const level = numberValue("volume", 0);
    if (level > 0) U.restoreVolume = level;
    setVolume(level > 0 ? 0 : U.restoreVolume);
  };
  function buildRemote() {
    const list = id("irMappedList"); const details = make("details", "disclosure ir-mappings");
    const sum = make("summary", "", tr("ui.allMappings", "Összes hozzárendelés")); sum.id = "irMappingSummary";
    list.before(details); details.append(sum, list);
    const sensitivity = id("irSensitivity").closest("label") || id("irSensitivity").parentElement;
    sensitivity.className = "ir-sensitivity";
    const range = make("span", "ir-sensitivity-range"); range.append(id("irSensitivity"), id("irSensitivityValue"));
    const sensitivityHelp = sensitivity.querySelector(".form-note");
    sensitivity.appendChild(range); if (sensitivityHelp) sensitivity.appendChild(sensitivityHelp); details.after(sensitivity);
  }
  function buildMobileNavigation() {
    const nav = make("nav", "mobile-navigation"); nav.setAttribute("aria-label", tr("ui.mobileNavigation", "Mobilnavigáció"));
    U.mobileButtons = {};
    for (const [view, tab, glyph] of [["player", "playerTab", "player-play"], ["stations", "stationsTab", "list"], ["sound", "soundTab", "adjustments-horizontal"]]) {
      const n = button(id(tab).textContent, glyph, () => showView(view)); n.dataset.mobileView = view; nav.appendChild(n); U.mobileButtons[view] = n;
    }
    U.moreDialog = dialog("mobileMoreDialog", tr("ui.more", "Több")); U.moreDialog.classList.add("mobile-more-dialog");
    const more = button(tr("ui.more", "Több"), "dots", () => openDialog(U.moreDialog));
    more.setAttribute("aria-haspopup", "dialog"); more.setAttribute("aria-controls", U.moreDialog.id); nav.appendChild(more); U.mobileButtons.more = more;
    const body = U.moreDialog.querySelector(".dialog-body");
    for (const [view, tab, glyph] of [["display", "displayTab", "device-desktop"], ["controls", "controlsTab", "adjustments-horizontal"], ["system", "systemTab", "settings"]]) {
      const n = button(id(tab).textContent, glyph, () => { U.moreDialog.close(); showView(view); }, "mobile-destination");
      n.dataset.mobileDestination = view; body.appendChild(n);
    }
    U.moreDialog.addEventListener("close", () => document.body.classList.remove("has-dialog"));
    U.moreDialog.addEventListener("click", e => { const r = U.moreDialog.getBoundingClientRect(); if (e.target === U.moreDialog && e.clientY < r.top) U.moreDialog.close(); });
    document.querySelector(".app-shell").appendChild(nav);
    let measuredWidth = 0;
    function fitMobileNavigation() {
      const width = nav.clientWidth;
      if (width !== measuredWidth) {
        measuredWidth = width;
        nav.classList.remove("long-labels");
        if (width && nav.scrollWidth > width) nav.classList.add("long-labels");
      }
      if (width) document.documentElement.style.setProperty("--mobile-nav-height", nav.offsetHeight + "px");
    }
    fitMobileNavigation();
    if (window.ResizeObserver) new ResizeObserver(fitMobileNavigation).observe(nav);
    else window.addEventListener("resize", fitMobileNavigation);
    window.matchMedia("(max-width: 760px)").addEventListener("change", e => { if (!e.matches && U.moreDialog.open) U.moreDialog.close(); });
  }
  U.syncConditional = () => {
    if (!U.ready) return;
    const auto = id("autoBrightness").checked, clock = id("displayClockEnabled").checked;
    document.querySelectorAll('.brightness-head .brightness-selector input').forEach(n => { n.checked = n.value === String(auto); });
    visible(id("brightness").closest("label"), !auto);
    const solarAvailable = typeof currentConfig.solarBrightness === "boolean";
    const solar = auto && solarAvailable && id("solarBrightness").checked;
    visible(id("solarToggleRow"), auto && solarAvailable);
    visible(id("solarLocation"), solar);
    ["dayStartTime", "nightStartTime"].forEach(name => {
      const input = id(name);
      visible(input.closest(".schedule-row"), auto);
      visible(input, !solar);
      visible(input.nextElementSibling, solar);
    });
    const mono = id("monoOutput").checked;
    visible(id("channelSelector"), typeof currentConfig.monoOutput === "boolean");
    visible(id("monoHelp"), mono);
    visible(id("soundBalance").closest("label"), !mono);
    visible(id("timeZone").closest("label"), auto || clock);
    ["displayIdleMode", "displayIdleSeconds"].forEach(name => visible(id(name).closest("label"), id("displayIdleEnabled").checked));
    visible(id("displayIdleBrightness").closest("label"), id("displayIdleEnabled").checked && id("displayIdleMode").value !== "blank");
    visible(id("encoderAutoPlayMs").closest("label"), id("encoderAutoPlayStation").checked);
    visible(id("streamRetryMs").closest("label"), id("streamRetryEnabled").checked);
    visible(id("secondEncoderEnabled").closest("label"), !!hardwareCapabilities.encoder2?.available);
    const led = hardwareCapabilities.frontRgbLed;
    U.displayTabs.sync({ player: true, lights: true, led: !!(led?.runtimeConfig || led?.available), standby: true });
    const configured = !id("frontLedEnabled").disabled;
    visible(id("frontLedEnabled").closest("label"), configured);
    visible(id("frontLedAppearance"), configured);
    window.SRLedSettings?.lightControls?.();
    if (U.connectionKind === "mqtt") U.mqttFields.slice(1).forEach(name => visible(id(name).closest("label"), id("mqttEnabled").checked));
  };
  U.configuration = config => {
    U.lastConfiguration = config;
    if (!U.ready) return;
    U.eqConfig(config);
    U.languageConfig?.(config);
    if (typeof config.solarBrightness === "boolean") {
      const lat = config.solarLatitudeE2 / 100, lon = config.solarLongitudeE2 / 100;
      const location = lat === 47.50 && lon === 19.04 ? "Budapest" : lat.toFixed(2) + "°, " + lon.toFixed(2) + "°";
      disclosureLabel(id("solarLocation").querySelector("summary"), tr("display.solarLocation", "Helyszín") + " · " + location);
      const form = id("solarLocationForm"), latitude = id("solarLatitude"), longitude = id("solarLongitude");
      if (!form.dataset.editing || (Math.round(latitude.valueAsNumber * 100) === config.solarLatitudeE2 &&
                                    Math.round(longitude.valueAsNumber * 100) === config.solarLongitudeE2)) {
        latitude.value = String(lat); longitude.value = String(lon);
        delete form.dataset.editing;
      }
    }
    if (U.connectionKind && !U.committing) {
      Object.entries(U.draft).forEach(([name, value]) => { const n = id(name); if (n.type === "checkbox") n.checked = value; else n.value = value; });
    }
    (U.secondFields || []).forEach(([source, target]) => { if (document.activeElement !== id(target)) id(target).value = String(Number(id(source).value) / 1000); });
    const activeMappings = activeIrActions();
    const learned = activeMappings.filter(item => String(config[irKey(item.action)] || "0") !== "0").length;
    disclosureLabel(id("irMappingSummary"), tr("ui.mappingCount", "Összes hozzárendelés ({count}/{total})", { count: learned, total: activeMappings.length }));
    const learning = !!config.irActionLearning; const active = selectedIrAction || config.irActionLearning;
    visible(id("irPrimaryCode").closest(".learn-display"), !learning);
    visible(document.querySelector('[onclick="cancelIrLearning()"]'), learning);
    visible(document.querySelector('[onclick="clearSelectedIr()"]'), !!active && String(config[irKey(active)] || "0") !== "0");
    if (active && !learning && String(config[irKey(active)] || "0") !== "0") id("irPanelHelp").textContent = tr("ui.keyLearned", "A gomb elmentve. Válassz másikat a folytatáshoz.");
    id("irMappedList").querySelectorAll(".mapped-pill").forEach((n, i) => {
      n.setAttribute("role", "button"); n.tabIndex = hardwareCapabilities.ir?.available ? 0 : -1;
      n.onclick = () => startIrLearning(n.dataset.irAction);
      n.onkeydown = e => { if (e.key === "Enter" || e.key === " ") { e.preventDefault(); n.click(); } };
    });
    U.syncConditional(); U.transport(); U.updateLayoutPreview();
  };
  // Same 480x320 grid as display.cpp, shared with the volume preview.
  const meterTop = 246, meterBaseline = 311, meterHeight = meterBaseline - meterTop;
  const meterHalfHeight = Math.floor(meterHeight / 2), meterAxis = meterTop + meterHalfHeight;
  function createPreviewMeter(footer) {
    const reduced = window.matchMedia?.("(prefers-reduced-motion: reduce)");
    let inView = !window.IntersectionObserver, style = "", frame = null, lastDraw = -Infinity;
    const heights = new Int16Array(signatureShape.length);
    const bars = signatureShape.map((_, i) => {
      const bar = document.createElementNS(footer.namespaceURI, "rect");
      bar.setAttribute("x", 51 + i * 16);
      bar.setAttribute("width", 9);
      bar.setAttribute("rx", 3);
      bar.setAttribute("fill", "currentColor");
      return bar;
    });

    // One synthetic rhythm with a quick attack and a longer release. The
    // spectrum responds by frequency, the VUs by left/right channel level.
    function pulse(time) {
      const phase = time % 1;
      return phase < .14 ? phase / .14 : ((1 - phase) / .86) ** 2;
    }
    function draw(beat) {
      const kick = pulse(beat), snare = pulse(beat / 2 + .5), hat = pulse(beat * 2);
      const melody = 10 + 3.8 * Math.sin(beat * 1.24);
      const level = .25 + .47 * kick + .16 * snare + .14 * hat;
      const pan = .11 * Math.sin(beat * 2.7) + .05 * Math.sin(beat * 5.2);
      const centered = style !== "bars", classic = style === "classic";
      const axis = centered ? meterAxis : meterBaseline;
      const half = bars.length / 2;
      for (let i = 0; i < bars.length; ++i) {
        let height;
        if (style === "spectrum") {
          const bass = Math.max(0, 1 - i / 8);
          const mid = Math.max(0, 1 - Math.abs(i - melody) / 5);
          const treble = Math.max(0, (i - 13) / 10);
          const texture = .7 + .28 * Math.sin(i * 2.4 + beat * (3 + i * .19));
          const energy = .18 + bass * (.36 + .6 * kick) + mid * (.35 + .5 * snare) + treble * (.12 + .56 * hat);
          height = Math.round(meterHalfHeight * Math.min(1, energy * texture));
        } else {
          const left = i < half, distance = left ? half - 1 - i : i - half;
          const channel = Math.min(1, level + (left ? pan : -pan));
          const shape = signatureShape[classic && left ? distance : i];
          height = Math.max(2, Math.round(channel * shape * (centered ? meterHalfHeight : meterHeight) / 255));
          if (classic) {
            // Same centre-out activation curve as classicVuActiveBars().
            const signal = Math.max(0, (channel * 127 - 5) / 122);
            if (distance >= Math.round((signal + Math.sqrt(signal)) * half / 2)) height = 0;
          }
        }
        if (heights[i] === height) continue;
        heights[i] = height;
        bars[i].setAttribute("y", axis - height);
        bars[i].setAttribute("height", centered && height ? height * 2 + 1 : height);
      }
    }
    function tick(now) {
      if (now - lastDraw >= 32) {
        lastDraw = now;
        draw(now / 550);
      }
      frame = requestAnimationFrame(tick);
    }
    function sync() {
      if (frame !== null) cancelAnimationFrame(frame);
      frame = null;
      if (!style) return;
      if (reduced?.matches) draw(.14);
      else if (inView && !document.hidden) frame = requestAnimationFrame(tick);
    }
    if (window.IntersectionObserver) {
      new IntersectionObserver(([entry]) => { inView = entry.isIntersecting; sync(); }).observe(footer);
    }
    reduced?.addEventListener?.("change", sync);
    document.addEventListener("visibilitychange", sync);
    return nextStyle => {
      if (style === nextStyle) return;
      if (!style) footer.replaceChildren(...bars);
      style = nextStyle;
      heights.fill(-1);
      if (style) draw(.14);
      sync();
    };
  }
  let setPreviewMeter;
  U.updateLayoutPreview = () => {
    if (!U.ready) return;
    const state = U.lastPlayer || {};
    const savedMode = id("displayFooterMode").value, style = id("displayVuStyle").value;
    const mode = savedMode === "controls" && id("displayFooterControls").disabled ? "spectrum" : savedMode;
    const source = id("displayArtworkMode").value, invert = id("displayInvert").checked;
    const cover = id("webCoverArt");
    const title = id("current-station").textContent || state.station || "SimpleRadio";
    const artist = id("playerArtist").textContent || id("meta").textContent;
    const guest = id("playerGuest").textContent || "";
    const volume = numberValue("volume", state.volume || 0);
    const label = [mode !== savedMode ? tr("display.footer.spectrum", "Spektrum") : id("displayFooterMode").selectedOptions[0]?.textContent,
      mode === "vu" ? id("displayVuStyle").selectedOptions[0]?.textContent : ""].filter(Boolean).join(" · ");
    const key = JSON.stringify([mode, style, source, invert, cover.style.backgroundImage, title, artist, guest, volume, label, mode === "controls" && state.playing]);
    if (U.layoutPreviewKey === key) return;
    U.layoutPreviewKey = key;
    id("layoutPreviewScreen").classList.toggle("is-inverted", invert);
    id("layoutPreviewScreen").classList.toggle("footer-off", mode === "off");
    const art = id("layoutPreviewArt"); art.style.backgroundImage = cover.style.backgroundImage;
    art.textContent = cover.style.backgroundImage ? "" : cover.textContent;
    art.classList.toggle("is-album", source === "album" && !!(state.albumArtworkPath || state.hasStreamImage));
    id("layoutPreviewTitle").textContent = title;
    id("layoutPreviewArtist").textContent = artist;
    visible(id("layoutPreviewArtist"), !!artist);
    id("layoutPreviewGuest").textContent = guest;
    visible(id("layoutPreviewGuest"), !!guest);
    id("layoutPreviewInfo").classList.toggle("has-guest", !!guest);
    id("layoutPreviewMode").textContent = label;
    const footer = id("layoutPreviewFooter");
    const meter = mode === "spectrum" ? mode : mode === "vu" ? style : "";
    if (meter && !setPreviewMeter) setPreviewMeter = createPreviewMeter(footer);
    setPreviewMeter?.(meter);
    if (meter) return;
    const rect = (x, y, width, height, color = "currentColor", radius = 3) =>
      `<rect x="${x}" y="${y}" width="${width}" height="${height}" rx="${radius}" fill="${color}"/>`;
    const text = (value, x, y, size, color = "currentColor", anchor = "middle", maxWidth = 436) => {
      const fitted = String(value).slice(0, Math.floor(maxWidth / (size * .57)));
      const caption = fitted.length < String(value).length ? fitted.slice(0, -1) + "…" : fitted;
      return `<text x="${x}" y="${y}" font-size="${size}" fill="${color}" text-anchor="${anchor}">${esc(caption)}</text>`;
    };
    let drawing = "";
    if (mode === "controls") {
      drawing = '<rect x="12" y="254" width="456" height="56" rx="20" fill="var(--rail)" stroke="var(--line)"/>' +
        '<rect x="102" y="261" width="48" height="42" rx="14" fill="var(--accent)" opacity=".16"/>' +
        rect(240, 269, 1, 26, "var(--line)", 0);
      ["player-skip-back", state.playing ? "player-stop" : "player-play", "player-skip-forward", "list", "volume", "settings"].forEach((name, i) => {
        drawing += `<use href="${esc("icons.svg" + assetQuery + "#" + name)}" x="${36 + i * 76}" y="268" width="28" height="28" color="${i === 1 ? "var(--accent)" : "var(--text)"}"/>`;
      });
    } else if (mode === "volume") {
      const fillUnits = Math.floor((volume * 24 * 256 + 50) / 100);
      signatureShape.forEach((shape, i) => {
        const ghost = Math.max(2, Math.floor(shape * meterHalfHeight / (255 * 3)));
        drawing += rect(51 + i * 16, meterAxis - ghost, 9, ghost * 2 + 1, "var(--line)");
        const fill = Math.min(256, fillUnits - i * 256);
        if (fill <= 0) return;
        const target = Math.max(2, Math.floor(Math.max(76, Math.min(246, shape)) * meterHalfHeight / 255));
        const height = Math.max(2, Math.floor(target * fill / 256));
        drawing += rect(51 + i * 16, meterAxis - height, 9, height * 2 + 1);
      });
    } else if (mode === "station") {
      drawing = '<g font-weight="700">' + text(state.station || "SimpleRadio", 240, 296, 32) + '</g>';
    } else if (mode === "datetime") {
      const now = new Date(), pad = n => String(n).padStart(2, "0");
      const separator = document.documentElement.lang === "hu" ? "." : "-";
      const date = [now.getFullYear(), pad(now.getMonth() + 1), pad(now.getDate())].join(separator) + (separator === "." ? "." : "");
      drawing = '<g font-weight="700">' + text(date + "  " + pad(now.getHours()) + ":" + pad(now.getMinutes()), 240, 296, 32) + '</g>';
    }
    footer.innerHTML = drawing;
  };
  U.systemStatus = status => {
    U.lastStatus = status; if (!U.ready) return;
    // showView('system') requests fresh status. Avoid competing with the
    // player assets and artwork when startup also loads the system status.
    if (!id("systemView").classList.contains("hidden")) U.networkName(status.wifi);
    const system = status.system || {};
    id("overviewWifiState").textContent = status.wifi?.connected ? tr("status.connected", "Csatlakozva") : tr("status.disconnected", "Nincs kapcsolat");
    id("overviewFirmware").textContent = system.version || "—";
    id("overviewChip").textContent = system.chipModel || "—"; id("overviewUptime").textContent = formatDuration(system.uptimeMs);
    id("connectionMqtt").textContent = id("statusMqtt").textContent;
  };
  U.transport = () => {
    if (!U.ready) return;
    const active = playing && !(U.lastPlayer && streamConnectionMessage(U.lastPlayer));
    document.querySelectorAll("#stations .station-playing").forEach(n => { n.hidden = !active; });
  };
  U.state = state => {
    const volumeChanged = state.volume !== U.lastPlayer?.volume;
    U.lastPlayer = state; if (!U.ready) return;
    if (volumeChanged) window.SRLedSettings?.volumeChanged?.();
    U.eqState(state);
    const connection = streamConnectionMessage(state);
    const hasSong = state.playing && !connection && (state.title || state.artist);
    const caption = hasSong ? playerCaption(state.title || "", state.artist || "") : { title: "", artist: "", guest: "" };
    id("headerTrack").textContent = hasSong ? state.title || state.artist : "";
    id("headerTrack").title = id("headerTrack").textContent;
    id("playerStationName").textContent = hasSong ? state.station || "" : "";
    id("playerStationName").title = id("playerStationName").textContent;
    id("current-station").textContent = hasSong ? caption.title || state.station || tr("state.noStation", "Nincs állomás") : state.station || tr("state.chooseStation", "Állomás kiválasztása");
    id("playerArtist").textContent = caption.artist; visible(id("playerArtist"), !!caption.artist);
    id("playerGuest").textContent = caption.guest; visible(id("playerGuest"), !!caption.guest);
    id("current-station").title = (hasSong && state.title) || id("current-station").textContent;
    id("playerArtist").title = (hasSong && state.artist) || "";
    if (id("current-station").textContent !== lastHeading) fitPlayerTitle();
    id("meta").textContent = connection || (!state.playing ? tr("state.playbackPaused", "Lejátszás megállítva") : hasSong ? "" : tr("state.noMetadata", "Nincs számadat"));
    visible(id("meta"), !!id("meta").textContent);
    id("playState").textContent = !state.playing ? tr("status.stopped", "Megállítva") : connection ? tr("status.connecting", "Kapcsolódás…") : tr("status.playing", "Lejátszás");
    if (state.volume === 0 && state.restoreVolume > 0 && state.restoreVolume <= 100)
      U.restoreVolume = state.restoreVolume;
    U.volume(numberValue("volume", state.volume)); U.transport(); U.updateLayoutPreview();
  };
  U.view = view => {
    if (!U.ready) return; closeMenus();
    if (document.body.dataset.view !== view) {
      U.closeVolume();
      window.scrollTo({ top: 0, behavior: "instant" });
    }
    document.body.dataset.view = view;
    const tab = id(view + "Tab"), strip = tab?.parentElement;
    if (strip?.clientWidth && strip.scrollWidth > strip.clientWidth) {
      const bounds = strip.getBoundingClientRect(), item = tab.getBoundingClientRect();
      if (item.left < bounds.left) strip.scrollLeft += item.left - bounds.left;
      else if (item.right > bounds.right) strip.scrollLeft += item.right - bounds.right;
    }
    const active = ["player", "stations", "sound"].includes(view) ? view : "more";
    Object.entries(U.mobileButtons || {}).forEach(([key, n]) => { n.classList.toggle("active", key === active); if (key === active) n.setAttribute("aria-current", "page"); else n.removeAttribute("aria-current"); });
    U.moreDialog?.querySelectorAll("[data-mobile-destination]").forEach(n => { n.classList.toggle("active", n.dataset.mobileDestination === view); });
    if (view !== "stations" && U.stationDialog.open) U.stationDialog.close();
    if (view !== "stations" && U.logoDialog.open) U.logoDialog.close();
    if (view !== "system" && U.connectionDialog.open) U.connectionDialog.close();
  };
  function init() {
    buildStations(); buildSystem(); buildSettings(); buildPlayer(); buildRemote(); buildMobileNavigation();
    document.querySelectorAll(".disclosure > summary").forEach(n => { if (!n.querySelector(".ui-icon")) disclosureLabel(n, n.textContent); });
    for (const viewport of [window, window.visualViewport]) {
      viewport?.addEventListener("resize", queuePopupPosition);
      viewport?.addEventListener("scroll", queuePopupPosition, { passive: true });
    }
    document.addEventListener("pointerdown", e => { if (!e.target.closest(".station-menu")) closeMenus(); });
    document.addEventListener("keydown", e => {
      if (e.key === "Escape") {
        const open = e.target.closest(".station-menu[open]");
        if (open) open.querySelector("summary").focus();
        closeMenus();
      }
    });
    document.querySelectorAll(".transport").forEach(group => group.querySelectorAll("button").forEach((n, i) => {
      iconButton(n, ["player-skip-back", "player-play", "player-skip-forward"][i]);
      if (i === 1) n.insertAdjacentHTML("beforeend", U.icon("player-stop"));
    }));
    document.querySelectorAll(".volume-step").forEach((n, i) => iconButton(n, i ? "plus" : "minus"));
    U.ready = true; document.body.classList.add("ui-ready"); document.body.dataset.view = "player"; applyLanguage(); renderStations(true);
    U.view("player"); U.otaStatus("");
    U.configuration(currentConfig); if (U.lastStatus) U.systemStatus(U.lastStatus); if (U.lastPlayer) U.state(U.lastPlayer);
    U.saveState("success"); U.updateUploadButton();
  }
  // The startup queue calls this once app.js has defined its player state.
  U.start = init;
})();
