"use strict";
const $ = (id) => document.getElementById(id);
const TOKEN = location.pathname.split("/")[1];        // URL: /<token>/...
const api = (p) => `/${TOKEN}${p}`;

let offline = false, pollTimer = null, heartbeatTimer = null;
let submitting = false;
let lastAnyRunning = false;
let lastJobsCount = 0;

const hiddenJobs = new Set();      // client-side "Hide" on finished cards
const cardEls = new Map();         // job_id -> { el, sig, terminal }
const prevOutcomes = new Map();    // "job:index" -> outcome (aria-live transitions)

const isTerminal = (s) => s === "done" || s === "failed" || s === "cancelled";

async function jfetch(url, opts) {
  let r;
  try {
    r = await fetch(url, opts);
  } catch (e) {
    showOffline();
    throw e;
  }
  const ct = r.headers.get("content-type") || "";
  if (r.status === 404 && url.includes("/api/") && !ct.includes("application/json")) {
    showOffline();
    throw new Error("gone");
  }
  return r;
}

async function readErrorMessage(r, fallback) {
  try {
    const ct = r.headers.get("content-type") || "";
    if (ct.includes("application/json")) {
      const data = await r.json();
      if (data && data.error && data.error.message) return data.error.message;
    }
  } catch (e) { /* fall through to fallback */ }
  return fallback;
}

function showOffline(msg) {
  if (offline) return;
  offline = true;
  document.querySelectorAll("dialog[open]").forEach(d => d.close());
  if (msg) $("offlineText").textContent = msg;
  $("offline").hidden = false;
  $("drop").classList.add("disabled");
  document.querySelectorAll("button").forEach(b => { b.disabled = true; });
  // Download links are <a>, not <button>: disable for both pointer and keyboard.
  document.querySelectorAll("#jobs a").forEach(a => {
    a.setAttribute("aria-disabled", "true");
    a.tabIndex = -1;
    a.removeAttribute("href");
    a.classList.add("disabled-link");
  });
  stopTimers();
}

function stopTimers() {
  if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
  if (heartbeatTimer) { clearInterval(heartbeatTimer); heartbeatTimer = null; }
}

function announce(text) { $("announcer").textContent = text; }

// Map a mark-mode radio value to the server options it sends. One mutually
// exclusive choice replaces the old legacy/force/preset trio, so invalid
// combinations cannot be expressed at all.
function modeOptions(group, customRect) {
  const el = document.querySelector(`input[name="${group}"]:checked`);
  const mode = el ? el.value : "auto";
  const o = {};
  if (mode === "usual") o.forceRemove = true;
  if (mode === "older") { o.legacy = true; o.forceRemove = true; }  // --force --legacy
  if (el && el.dataset.preset && (mode === "small" || mode === "large"))
    o.geoPreset = el.dataset.preset;
  if (mode === "custom" && customRect) o.rect = customRect;
  return o;
}

function makePastedFilename(mime, index) {
  const now = new Date();
  const pad = (n) => String(n).padStart(2, "0");
  const stamp = `${now.getFullYear()}${pad(now.getMonth() + 1)}${pad(now.getDate())}-` +
                `${pad(now.getHours())}${pad(now.getMinutes())}${pad(now.getSeconds())}`;
  const ext = mime === "image/jpeg" ? "jpg"
            : mime === "image/webp" ? "webp"
            : "png";
  const suffix = index > 0 ? `-${index + 1}` : "";
  return `pasted-${stamp}${suffix}.${ext}`;
}

function installBackdropFallback(dialogs) {
  if ("closedBy" in HTMLDialogElement.prototype) return;
  const isOutside = (d, e) => {
    const r = d.getBoundingClientRect();
    return e.target === d &&
      (e.clientX < r.left || e.clientX > r.right ||
       e.clientY < r.top || e.clientY > r.bottom);
  };
  dialogs.forEach(d => {
    let downOutside = false;
    d.addEventListener("pointerdown", (e) => { downOutside = isOutside(d, e); });
    d.addEventListener("pointerup", (e) => {
      if (downOutside && isOutside(d, e)) d.close();
      downOutside = false;
    });
    d.addEventListener("pointercancel", () => { downOutside = false; });
  });
}

async function init() {
  try {
    const v = await (await jfetch(api("/api/version"))).json();
    $("version").textContent = "v" + v.version;
    const servedPresets = v.presets || [];
    // A preset the server does not know degrades to disabled-with-a-reason
    // instead of a 400 on every upload.
    document.querySelectorAll("input[data-preset]").forEach(r => {
      if (!servedPresets.includes(r.dataset.preset)) {
        r.disabled = true;
        r.closest("label").title = "Not available in this build of wmr";
        r.closest("label").classList.add("muted");
      }
    });
    if (v.features && v.features.denoise_ai) {
      document.querySelector('#denoise option[value="ai"]').hidden = false;
      document.querySelector('#rdenoise option[value="ai"]').hidden = false;
    }
    checkUpdate(v.update);                       // fresh-cache result is already here
    renderMacosApp(v.macos_app);
    setTimeout(async () => {                     // the background fetch resolves later
      if (offline) return;
      try { checkUpdate((await (await jfetch(api("/api/version"))).json()).update); }
      catch (e) { /* offline banner already up */ }
    }, 4000);
  } catch (e) { /* offline banner already up */ }
  await refreshJobs();

  // Drop anywhere on the page feeds the same submit path; without this a
  // miss-drop lets the browser navigate away to display the image.
  document.addEventListener("dragover", e => e.preventDefault());
  document.addEventListener("drop", e => {
    e.preventDefault();
    if (e.dataTransfer && e.dataTransfer.files.length) submit([...e.dataTransfer.files]);
  });
  let dragDepth = 0;                             // enter/leave counter: no flicker
  $("drop").addEventListener("dragenter", () => { if (++dragDepth) $("drop").classList.add("dragging"); });
  $("drop").addEventListener("dragleave", () => { if (--dragDepth <= 0) { dragDepth = 0; $("drop").classList.remove("dragging"); } });
  $("drop").addEventListener("drop", () => { dragDepth = 0; $("drop").classList.remove("dragging"); });

  $("browse").addEventListener("click", () => $("file").click());
  $("drop").addEventListener("click", (e) => {
    if (offline || submitting) return;
    if (e.target.closest("button, a, input")) return;
    $("file").click();
  });

  // Reset after reading: browsers fire no change event when the picker
  // re-selects the SAME files.
  $("file").addEventListener("change", (e) => { submit([...e.target.files]); e.target.value = ""; });

  // Global clipboard paste for images (ignores text inputs and offline state).
  document.addEventListener("paste", (e) => {
    if (offline) return;
    const t = e.target;
    if (t && (t.isContentEditable || t.tagName === "TEXTAREA" ||
              (t.tagName === "INPUT" && !/^(checkbox|radio|button|submit|reset|range|file)$/i.test(t.type)))) {
      return;
    }
    const cd = e.clipboardData;
    if (!cd) return;
    const raw = [];
    if (cd.items && cd.items.length) {
      for (const item of cd.items) {
        if (item.kind === "file" && item.type.startsWith("image/")) {
          const f = item.getAsFile();
          if (f) raw.push(f);
        }
      }
    } else if (cd.files && cd.files.length) {
      for (const f of cd.files) {
        if (f.type.startsWith("image/")) raw.push(f);
      }
    }
    if (!raw.length) return;
    e.preventDefault();
    let unnamedIdx = 0;
    const named = raw.map(f => {
      if (f.name) return f;
      const fname = makePastedFilename(f.type, unnamedIdx++);
      return new File([f], fname, { type: f.type || "image/png" });
    });
    submit(named);
  });

  // Hidden finished cards come back on demand (display-only; jobs stay on server).
  $("showHidden").addEventListener("click", () => { hiddenJobs.clear(); refreshJobs(); });

  // The closed Advanced summary reflects non-default choices, so a leftover
  // pick cannot silently apply to the next drop.
  const updateSummary = () => {
    const bits = [];
    const mode = document.querySelector('input[name="markmode"]:checked');
    if (mode && mode.value !== "auto")
      bits.push(mode.closest("label").querySelector("strong").textContent.toLowerCase());
    if ($("denoise").value !== "off") bits.push("cleanup: " + $("denoise").value);
    if ($("keepprov").checked) bits.push("keep provenance");
    $("advanced").querySelector("summary").textContent =
      bits.length ? `Advanced (${bits.join(" · ")})` : "Advanced";
    $("denoiseHint").textContent = {
      off: "Undo the overlay exactly, with no other change (recommended).",
      soft: "Gentle blur over the spot, for when a faint trace remains.",
      ns: "Fill the spot in from the surrounding pixels.",
      telea: "Fill the spot in from the surrounding pixels (a second algorithm).",
      ai: "Neural cleanup of the spot; the slowest option.",
    }[$("denoise").value] || "";
  };
  document.querySelectorAll('#markmode input, #denoise, #keepprov')
    .forEach(el => el.addEventListener("change", updateSummary));
  updateSummary();

  // Quit dialog: native modal replacement for window.confirm().
  $("quit").addEventListener("click", () => {
    if (lastAnyRunning) {
      $("quitBody").textContent =
        "Running jobs will be cancelled and all temporary session files will be deleted. This page will go offline.";
    } else if (lastJobsCount > 0) {
      $("quitBody").textContent =
        "Temporary session files from your jobs will be deleted, and this page will go offline.";
    } else {
      $("quitBody").textContent = "wmr will stop and this page will go offline.";
    }
    $("quitConfirm").disabled = false;
    $("quitDialog").showModal();
  });
  $("quitConfirm").addEventListener("click", async () => {
    $("quitConfirm").disabled = true;
    $("quit").disabled = true;
    $("quitDialog").close();
    try {
      await jfetch(api("/api/shutdown"), { method: "POST" });
      showOffline("wmr was stopped from this page. Restart wmr and open the new URL it prints.");
    } catch (e) { /* jfetch already showed the offline banner */ }
  });

  // Pause polling & heartbeat while tab is hidden; refresh immediately when visible.
  document.addEventListener("visibilitychange", () => {
    if (document.hidden) {
      stopTimers();
    } else {
      if (document.title.startsWith("Done")) document.title = "wmr";
      if (!offline) refreshJobs();
    }
  });

  installBackdropFallback([$("compare"), $("manual"), $("quitDialog")]);
  initCompareEvents();
  initRetryEvents();
}

function checkUpdate(u) {
  if (!(u && u.known && u.newer)) return;
  $("updateLatest").textContent = u.latest;
  $("updateLink").href = u.url;
  $("updateNotice").hidden = false;
}

function options() {
  return Object.assign(modeOptions("markmode"), {
    denoise: $("denoise").value,
    keepProvenance: $("keepprov").checked,
  });
}

const FILE_CAP_BYTES = 209715200;                      // 200 MiB per-file server cap
const JOB_CAP_BYTES = 1073741824, JOB_CAP_FILES = 100;

async function submit(files) {
  if (offline || !files.length || submitting) return;
  $("dropMsg").hidden = true;
  $("dropMsg").textContent = "";

  const oversized = [];
  const valid = [];
  for (const f of files) {
    if (f.size > FILE_CAP_BYTES) oversized.push(f.name || "(unnamed)");
    else valid.push(f);
  }

  const messages = [];
  if (oversized.length) {
    messages.push(
      `${oversized.length} file${oversized.length > 1 ? "s exceed" : " exceeds"} the 200 MiB limit: ` +
      oversized.slice(0, 5).join(", ") + (oversized.length > 5 ? "…" : "")
    );
  }
  if (!valid.length) {
    $("dropMsg").textContent = messages.join(" ");
    $("dropMsg").hidden = false;
    return;
  }

  // Split valid files into chunks obeying the per-job caps.
  const chunks = [];
  let cur = [], curB = 0;
  for (const f of valid) {
    if (cur.length && (cur.length >= JOB_CAP_FILES || curB + f.size > JOB_CAP_BYTES)) {
      chunks.push(cur); cur = []; curB = 0;
    }
    cur.push(f); curB += f.size;
  }
  if (cur.length) chunks.push(cur);

  submitting = true;
  const failedChunks = [];
  let lastReason = "";
  for (let c = 0; c < chunks.length; c++) {
    $("dropStatus").hidden = false;
    $("dropStatus").textContent =
      `Adding ${valid.length} file${valid.length > 1 ? "s" : ""}…` +
      (chunks.length > 1 ? ` (part ${c + 1} of ${chunks.length})` : "");
    const fd = new FormData();
    chunks[c].forEach(f => fd.append("files", f, f.name));
    fd.append("options", JSON.stringify(options()));
    try {
      const r = await jfetch(api("/api/jobs"), { method: "POST", body: fd });
      if (!r.ok) {
        const reason = await readErrorMessage(r, `HTTP ${r.status}`);
        if (reason) lastReason = reason;
        failedChunks.push(...chunks[c].map(f => f.name));
        continue;
      }
    } catch (e) {
      for (let k = c; k < chunks.length; k++)
        failedChunks.push(...chunks[k].map(f => f.name));
      break;
    }
  }
  submitting = false;
  $("dropStatus").hidden = true;
  $("dropStatus").textContent = "";

  if (failedChunks.length) {
    const reasonSeg = lastReason ? ` (${lastReason})` : "";
    messages.push(
      `${failedChunks.length} file${failedChunks.length > 1 ? "s" : ""} could not be uploaded${reasonSeg}: ` +
      failedChunks.slice(0, 5).join(", ") + (failedChunks.length > 5 ? "…" : "")
    );
  }
  if (messages.length) {
    $("dropMsg").textContent = messages.join(" ");
    $("dropMsg").hidden = false;
  }
  await refreshJobs();
  startPolling();
}

function startPolling() {
  if (pollTimer || offline || document.hidden) return;
  pollTimer = setInterval(refreshJobs, 500);
  if (heartbeatTimer) { clearInterval(heartbeatTimer); heartbeatTimer = null; }
}

function startHeartbeatIfIdle() {
  if (heartbeatTimer || pollTimer || offline || document.hidden) return;
  heartbeatTimer = setInterval(async () => {
    try { await jfetch(api("/api/version")); } catch (e) { /* banner is up */ }
  }, 12000);
}

const BADGE = {
  pending: "…",
  queued: "queued",
  removed: "removed",
  "no-watermark": "no watermark found",
  failed: "failed",
  "not-run": "skipped",
};

let refreshInFlight = null;
let refreshQueued = false;
function refreshJobs() {
  if (refreshInFlight) {
    refreshQueued = true;
    return refreshInFlight;
  }
  const run = async () => {
    do {
      refreshQueued = false;
      await doRefresh();
    } while (refreshQueued && !offline);
  };
  refreshInFlight = run().finally(() => { refreshInFlight = null; });
  return refreshInFlight;
}

async function doRefresh() {
  let jobs;
  try {
    const r = await jfetch(api("/api/jobs"));
    if (!r.ok) return;
    jobs = await r.json();
  } catch (e) { return; }

  lastJobsCount = jobs.length;
  const visible = jobs.filter(j => !hiddenJobs.has(j.job_id));

  // Skip fetching details for jobs already cached as terminal whose summary is still terminal.
  const toFetch = [];
  for (const j of visible) {
    const cached = cardEls.get(j.job_id);
    if (cached && cached.terminal && isTerminal(j.status)) continue;
    toFetch.push(j);
  }

  const fetched = new Map();
  if (toFetch.length) {
    const results = await Promise.all(toFetch.map(async (j) => {
      try {
        const r = await jfetch(api("/api/jobs/" + j.job_id));
        if (!r.ok) return [j.job_id, null];
        return [j.job_id, await r.json()];
      } catch (e) {
        return [j.job_id, null];
      }
    }));
    if (offline) return;
    for (const [id, data] of results) {
      if (data) fetched.set(id, data);
    }
  }

  let anyRunning = jobs.some(j => j.status === "queued" || j.status === "running");
  const seen = new Set();
  const orderedIds = [];

  for (const j of visible) {
    const existing = cardEls.get(j.job_id);
    if (existing && existing.terminal && isTerminal(j.status)) {
      seen.add(j.job_id);
      orderedIds.push(j.job_id);
      continue;
    }
    const full = fetched.get(j.job_id);
    if (!full) {
      if (existing) {
        seen.add(j.job_id);
        orderedIds.push(j.job_id);
      }
      continue;
    }
    if (full.status === "queued" || full.status === "running") anyRunning = true;
    seen.add(j.job_id);
    orderedIds.push(j.job_id);
    const sig = signature(full);
    const term = isTerminal(full.status);
    if (existing && existing.sig === sig) {
      existing.terminal = term;
      continue;
    }
    const el = renderJob(full);
    if (existing) existing.el.replaceWith(el);
    cardEls.set(j.job_id, { el, sig, terminal: term });
    announceTransitions(full);
  }

  // Prune cards no longer visible.
  for (const [id, { el }] of cardEls) {
    if (!seen.has(id)) {
      el.remove();
      cardEls.delete(id);
      for (const key of prevOutcomes.keys()) {
        if (key.startsWith(`${id}:`)) prevOutcomes.delete(key);
      }
    }
  }

  // Ensure exact newest-first DOM order without moving already-ordered nodes.
  const container = $("jobs");
  for (let idx = 0; idx < orderedIds.length; idx++) {
    const entry = cardEls.get(orderedIds[idx]);
    if (!entry) continue;
    const currentAtIdx = container.children[idx];
    if (currentAtIdx !== entry.el) {
      container.insertBefore(entry.el, currentAtIdx || null);
    }
  }

  lastAnyRunning = anyRunning;
  $("showHidden").hidden = hiddenJobs.size === 0;
  if (anyRunning) {
    startPolling();
  } else {
    if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
    startHeartbeatIfIdle();
  }
}

function signature(j) {
  return JSON.stringify([
    j.status, j.current_file_index, j.queue_position,
    j.files.map(f => [
      f.outcome, f.error, f.forced, f.geometry_source, f.bbox, f.score,
      f.passes, f.effective_passes, f.residual_cleaned, f.has_orig, f.mark_size, f.variant,
    ]),
  ]);
}

function announceTransitions(j) {
  j.files.forEach((f, i) => {
    const key = `${j.job_id}:${i}`;
    const was = prevOutcomes.get(key);
    if (was !== undefined && was !== f.outcome && f.outcome !== "pending") {
      const said = f.outcome === "removed" ? "watermark removed"
                 : f.outcome === "no-watermark" ? "no watermark found"
                 : f.outcome === "not-run" ? null : f.outcome;
      if (said) announce(`${f.name}: ${said}`);
      if (f.outcome === "removed" || f.outcome === "failed" || f.outcome === "not-run") {
        flashTitleIfHidden();
      }
    }
    prevOutcomes.set(key, f.outcome);
  });
}

function flashTitleIfHidden() {
  if (!document.hidden || document.title.startsWith("Done")) return;
  document.title = "Done · wmr";
}

function formatJobHeading(j, counts) {
  if (j.status === "running") {
    const cur = Math.min((j.current_file_index ?? 0) + 1, j.files.length);
    return `Running · file ${cur} of ${j.files.length}`;
  }
  if (j.status === "queued") {
    return `Queued · position ${Math.max(j.queue_position ?? 0, 1)} in line`;
  }
  const titleStatus = j.status ? (j.status[0].toUpperCase() + j.status.slice(1)) : "Done";
  const parts = [];
  if (counts.removed) parts.push(`${counts.removed} removed`);
  if (counts.noWatermark) parts.push(`${counts.noWatermark} no watermark`);
  if (counts.failed) parts.push(`${counts.failed} failed`);
  if (counts.notRun && j.status === "cancelled") parts.push(`${counts.notRun} skipped`);
  if (parts.length) return `${titleStatus} · ${parts.join(", ")}`;
  return `${titleStatus} (${j.files.length} file${j.files.length === 1 ? "" : "s"})`;
}

function renderJob(j) {
  const card = document.createElement("section");
  card.className = "job";

  const counts = { removed: 0, noWatermark: 0, failed: 0, notRun: 0 };
  for (const f of j.files) {
    if (f.outcome === "removed") counts.removed++;
    else if (f.outcome === "no-watermark") counts.noWatermark++;
    else if (f.outcome === "failed") counts.failed++;
    else if (f.outcome === "not-run") counts.notRun++;
  }

  const head = document.createElement("h2");
  head.textContent = formatJobHeading(j, counts);

  const headWrap = document.createElement("div");
  headWrap.className = "jobhead";
  headWrap.appendChild(head);

  if (counts.removed >= 2) {
    const zip = document.createElement("a");
    zip.className = "btn";
    zip.href = api(`/api/jobs/${j.job_id}/download.zip`);
    zip.download = "";
    zip.textContent = `Download all (${counts.removed})`;
    zip.setAttribute("aria-label", `Download all ${counts.removed} cleaned files`);
    headWrap.appendChild(zip);
  }

  if (j.status === "queued" || j.status === "running") {
    const c = document.createElement("button");
    c.type = "button";
    c.textContent = "Cancel";
    c.setAttribute("aria-label", "Cancel job");
    c.addEventListener("click", () => {
      c.disabled = true;
      c.textContent = "Cancelling…";
      jfetch(api(`/api/jobs/${j.job_id}/cancel`), { method: "POST" })
        .then(refreshJobs).catch(() => {});
    });
    headWrap.appendChild(c);
  } else {
    const h = document.createElement("button");
    h.type = "button";
    h.className = "hide";
    h.textContent = "Hide";
    h.setAttribute("aria-label", "Hide job");
    h.addEventListener("click", () => { hiddenJobs.add(j.job_id); refreshJobs(); });
    headWrap.appendChild(h);
  }
  card.appendChild(headWrap);

  if (j.status === "running" && j.files.length > 0) {
    const cur = Math.min((j.current_file_index ?? 0) + 1, j.files.length);
    const prog = document.createElement("progress");
    prog.value = cur;
    prog.max = j.files.length;
    prog.setAttribute("aria-label", "Job progress");
    card.appendChild(prog);
  }

  const list = document.createElement("ul");
  list.setAttribute("role", "list");
  j.files.forEach((f, i) => {
    const li = document.createElement("li");

    const mainRow = document.createElement("div");
    mainRow.className = "row-main";

    const name = document.createElement("span");
    name.className = "row-name";
    name.textContent = f.name;
    mainRow.appendChild(name);

    const outcome = f.outcome || "pending";
    const badge = document.createElement("span");
    badge.className = "badge " + outcome;
    badge.textContent = BADGE[outcome] || outcome;
    if (outcome === "pending") badge.setAttribute("aria-label", "working");
    mainRow.appendChild(badge);

    const actions = document.createElement("span");
    actions.className = "row-actions";

    if (outcome === "removed") {
      const a = document.createElement("a");
      a.className = "btn primary";
      a.href = api(`/api/jobs/${j.job_id}/files/${i}/image?kind=cleaned`);
      a.download = "";
      a.textContent = "Download";
      a.setAttribute("aria-label", `Download ${f.name}`);
      actions.appendChild(a);

      const cmp = document.createElement("button");
      cmp.type = "button";
      cmp.textContent = "Compare";
      cmp.setAttribute("aria-label", `Compare ${f.name}`);
      cmp.addEventListener("click", () => openCompare(j, i, f));
      actions.appendChild(cmp);

      if (f.has_orig) {
        const retryBtn = document.createElement("button");
        retryBtn.type = "button";
        retryBtn.textContent = "Retry…";
        retryBtn.setAttribute("aria-label", `Retry ${f.name}`);
        retryBtn.addEventListener("click", () => openRetry(j.job_id, i, f));
        actions.appendChild(retryBtn);
      }
    } else if (outcome === "no-watermark") {
      const m = document.createElement("button");
      m.type = "button";
      m.textContent = "Retry with a hint";
      m.setAttribute("aria-label", `Retry with a hint for ${f.name}`);
      m.addEventListener("click", () => openRetry(j.job_id, i, f));
      actions.appendChild(m);
    }

    if (actions.childNodes.length) mainRow.appendChild(actions);
    li.appendChild(mainRow);

    const metaRow = document.createElement("div");
    metaRow.className = "row-meta";
    if (outcome === "removed") renderTypeDetail(metaRow, f);
    if (f.error) {
      const e = document.createElement("span");
      e.className = "err";
      e.textContent = f.error;
      metaRow.appendChild(e);
    }
    if (metaRow.childNodes.length) li.appendChild(metaRow);

    list.appendChild(li);
  });
  card.appendChild(list);
  return card;
}

// The per-file detail line: "Watermark removed · {which mark} ({W} × {H} px)
// · {how the spot was chosen}[ · N passes (X.XX×)][ · halo cleaned]",
// plus the glance note on rows where no verifying search ran.
function renderTypeDetail(container, f) {
  const size = f.bbox ? f.bbox[2] : f.mark_size;
  const which = f.variant === "V1" ? "older watermark"
              : size >= 96 ? "large diamond" : "small diamond";
  const sizeSeg = size ? ` (${size} × ${size} px)` : "";
  const how = (f.forced || f.geometry_source === "model") ? "at its usual spot"
            : (f.geometry_source === "preset" || f.geometry_source === "rect") ? "at a known spot"
            : "found automatically";

  let text = `Watermark removed · ${which}${sizeSeg} · ${how}`;
  if ((f.passes && f.passes > 1) || (f.effective_passes && f.effective_passes > 1.05)) {
    const passCount = f.passes || 2;
    const eff = Number(f.effective_passes || passCount).toFixed(2);
    text += ` · ${passCount} passes (${eff}×)`;
  }
  if (f.residual_cleaned) {
    text += " · halo cleaned";
  }

  const line = document.createElement("span");
  line.className = "muted";
  line.textContent = text;
  container.appendChild(line);

  if (f.forced || f.geometry_source === "preset" || f.geometry_source === "rect") {
    const note = document.createElement("span");
    note.className = "muted glance";
    note.textContent = "Spot set without a search · worth a quick glance at the corner";
    container.appendChild(note);
  }
}

// Engine position model (core/types.hpp get_watermark_config), mirrored
// client-side for retry preview and mark_size fallback.
function markConfigFor(mode, W, H) {
  const large = W > 1024 && H > 1024;
  if (mode === "older") return large ? { n: 96, m: 64 } : { n: 48, m: 32 };   // V1
  if (mode === "small") return { n: 48, m: 96 };                              // preset
  if (mode === "large") return { n: 96, m: 192 };                             // preset
  if (large) return { n: 96, m: 192 };
  const long_s = Math.max(W, H), short_s = Math.min(W, H);
  const src = short_s >= 566 ? 2752 : short_s >= 550 ? 2816 : 2848;
  return { n: 36, m: Math.round(192 * long_s / src) };
}

/* ---------- Compare Dialog ---------- */
let cmpOpenSeq = 0;
let cmpMarkBBox = null;
let cmpSplitFrac = 0.5;   // 0 = all original, 1 = all cleaned (fraction of full image)
let cmpPeeking = false;
let cmpCurrent = null;    // { jobId, fileIndex, file }

function cmpVisibleSpan() {
  const stage = $("cmpStage"), stack = $("cmpStack");
  if (!$("compare").classList.contains("zoomed")) return { start: 0, end: 1 };
  const fullW = stack.offsetWidth;
  if (!fullW || fullW <= stage.clientWidth + 1) return { start: 0, end: 1 };
  const start = Math.max(0, Math.min(1, stage.scrollLeft / fullW));
  const end = Math.max(start, Math.min(1, (stage.scrollLeft + stage.clientWidth) / fullW));
  return { start, end };
}

function renderCmpSplit(frac, isPeek) {
  const f = Math.max(0, Math.min(1, frac));
  const pct = f * 100;
  $("cmpBwrap").style.clipPath = `inset(0 ${100 - pct}% 0 0)`;
  const line = $("cmpLine");
  line.style.left = pct + "%";
  const loading = $("cmpStack").classList.contains("loading");
  line.hidden = loading || isPeek;

  if (loading) {
    $("cmpChipCleaned").hidden = true;
    $("cmpChipOrig").hidden = true;
    return;
  }
  const { start, end } = cmpVisibleSpan();
  $("cmpChipCleaned").hidden = isPeek || f <= start + 0.002;
  $("cmpChipOrig").hidden = !isPeek && f >= end - 0.002;
}

function syncSliderFromSplit() {
  const { start, end } = cmpVisibleSpan();
  const t = end > start ? Math.max(0, Math.min(1, (cmpSplitFrac - start) / (end - start))) : 0.5;
  $("cmpSlider").value = String(Math.round(t * 1000));
}

function setCmpPeek(on) {
  cmpPeeking = Boolean(on);
  const btn = $("cmpPeek");
  btn.setAttribute("aria-pressed", String(cmpPeeking));
  btn.classList.toggle("active", cmpPeeking);
  renderCmpSplit(cmpPeeking ? 0 : cmpSplitFrac, cmpPeeking);
}

function setSplitFromClientX(clientX) {
  const rect = $("cmpStack").getBoundingClientRect();
  if (!rect.width) return;
  cmpSplitFrac = Math.max(0, Math.min(1, (clientX - rect.left) / rect.width));
  if (cmpPeeking) setCmpPeek(false);
  renderCmpSplit(cmpSplitFrac, false);
  syncSliderFromSplit();
}

function initCompareEvents() {
  const dlg = $("compare");
  const stage = $("cmpStage");
  const stack = $("cmpStack");
  const line = $("cmpLine");
  const peek = $("cmpPeek");

  $("cmpSlider").addEventListener("input", (e) => {
    const t = Number(e.target.value) / 1000;
    const { start, end } = cmpVisibleSpan();
    cmpSplitFrac = start + t * (end - start);
    if (cmpPeeking) setCmpPeek(false);
    renderCmpSplit(cmpSplitFrac, false);
  });

  stage.addEventListener("scroll", () => {
    if (!dlg.classList.contains("zoomed")) return;
    syncSliderFromSplit();
    renderCmpSplit(cmpPeeking ? 0 : cmpSplitFrac, cmpPeeking);
  });

  $("cmpShowBox").addEventListener("change", (e) => {
    $("cmpBox").hidden = !cmpMarkBBox || !e.target.checked;
  });

  $("cmpZoom").addEventListener("change", () => {
    $("cmpBox").hidden = !cmpMarkBBox || !$("cmpShowBox").checked;
    applyZoom(cmpMarkBBox);
  });

  // Dragging directly on the split line always scrubs seamlessly (zoomed or not).
  let lineDragging = false;
  line.addEventListener("pointerdown", (e) => {
    if (e.button !== 0 && e.pointerType === "mouse") return;
    e.stopPropagation();
    e.preventDefault();
    lineDragging = true;
    line.setPointerCapture(e.pointerId);
    setSplitFromClientX(e.clientX);
  });
  line.addEventListener("pointermove", (e) => {
    if (!lineDragging) return;
    setSplitFromClientX(e.clientX);
  });
  const endLineDrag = () => { lineDragging = false; };
  line.addEventListener("pointerup", endLineDrag);
  line.addEventListener("pointercancel", endLineDrag);

  // Dragging on .cmp scrubs when unzoomed; when zoomed, a click (without drag)
  // jumps the split to that x coordinate without interfering with scrolling.
  let stackDragging = false;
  let stackPressed = false;
  let downX = 0, downY = 0;
  stack.addEventListener("pointerdown", (e) => {
    if (e.button !== 0 && e.pointerType === "mouse") return;
    if (e.target === line) return;
    stackPressed = true;
    downX = e.clientX;
    downY = e.clientY;
    if (!dlg.classList.contains("zoomed")) {
      stackDragging = true;
      stack.setPointerCapture(e.pointerId);
      setSplitFromClientX(e.clientX);
    }
  });
  stack.addEventListener("pointermove", (e) => {
    if (!stackDragging) return;
    setSplitFromClientX(e.clientX);
  });
  stack.addEventListener("pointerup", (e) => {
    const wasPressed = stackPressed;
    stackPressed = false;
    if (stackDragging) {
      stackDragging = false;
      return;
    }
    if (wasPressed && dlg.classList.contains("zoomed")) {
      const dist = Math.hypot(e.clientX - downX, e.clientY - downY);
      if (dist < 5) setSplitFromClientX(e.clientX);
    }
  });
  stack.addEventListener("pointercancel", () => {
    stackDragging = false;
    stackPressed = false;
  });

  // Hold to peek Original: hold via pointer or Space/Enter, or toggle on synthetic click.
  let peekFromPointer = false;
  let suppressNextClick = false;
  peek.addEventListener("pointerdown", (e) => {
    if (e.button !== 0 && e.pointerType === "mouse") return;
    peekFromPointer = true;
    suppressNextClick = true;
    try { peek.setPointerCapture(e.pointerId); } catch (err) { /* ignore */ }
    setCmpPeek(true);
  });
  const releasePointerPeek = () => {
    if (!peekFromPointer) return;
    peekFromPointer = false;
    setCmpPeek(false);
    setTimeout(() => { suppressNextClick = false; }, 0);
  };
  peek.addEventListener("pointerup", releasePointerPeek);
  peek.addEventListener("pointercancel", releasePointerPeek);
  peek.addEventListener("keydown", (e) => {
    if (e.key !== " " && e.key !== "Enter") return;
    e.preventDefault();
    if (!e.repeat) {
      setCmpPeek(true);
    }
  });
  peek.addEventListener("keyup", (e) => {
    if (e.key !== " " && e.key !== "Enter") return;
    e.preventDefault();
    setCmpPeek(false);
  });
  peek.addEventListener("blur", () => {
    peekFromPointer = false;
    suppressNextClick = false;
    if (cmpPeeking) setCmpPeek(false);
  });
  peek.addEventListener("click", () => {
    if (suppressNextClick) { suppressNextClick = false; return; }
    setCmpPeek(!cmpPeeking);
  });

  $("cmpRetry").addEventListener("click", () => {
    const cur = cmpCurrent;
    dlg.close();
    if (cur) openRetry(cur.jobId, cur.fileIndex, cur.file);
  });

  dlg.addEventListener("close", () => {
    peekFromPointer = false;
    suppressNextClick = false;
    setCmpPeek(false);
    resetZoom();
  });
}

function openCompare(j, i, f) {
  const seq = ++cmpOpenSeq;
  cmpCurrent = { jobId: j.job_id, fileIndex: i, file: f };
  cmpMarkBBox = null;
  cmpSplitFrac = 0.5;
  setCmpPeek(false);
  resetZoom();

  $("cmpTitle").textContent = f.name;
  $("cmpZoom").checked = false;
  $("cmpZoom").disabled = true;
  $("cmpBox").hidden = true;
  $("cmpRetry").hidden = !f.has_orig;
  $("cmpStack").classList.add("loading");
  $("cmpLine").hidden = true;
  $("cmpChipCleaned").hidden = true;
  $("cmpChipOrig").hidden = true;

  const a = $("cmpA"), bImg = $("cmpB"), box = $("cmpBox"), stack = $("cmpStack");
  let loadedA = false, loadedB = false, revealed = false;

  const maybeReveal = () => {
    if (seq !== cmpOpenSeq || revealed || !loadedA || !loadedB) return;
    revealed = true;

    if (a.naturalWidth && a.naturalHeight) {
      stack.style.setProperty("--cmp-nat-w", a.naturalWidth + "px");
      stack.style.setProperty("--cmp-ratio", String(a.naturalWidth / a.naturalHeight));
    }

    let b = f.bbox;
    if (!b && f.mark_size && a.naturalWidth) {
      const { n, m } = markConfigFor(f.variant === "V1" ? "older" : "usual",
                                     a.naturalWidth, a.naturalHeight);
      b = [a.naturalWidth - m - n, a.naturalHeight - m - n, n, n];
    }
    if (b && a.naturalWidth && a.naturalHeight) {
      cmpMarkBBox = b;
      $("cmpZoom").disabled = false;
      const [x, y, w, h] = b;
      box.style.left = (x / a.naturalWidth * 100) + "%";
      box.style.top = (y / a.naturalHeight * 100) + "%";
      box.style.width = (w / a.naturalWidth * 100) + "%";
      box.style.height = (h / a.naturalHeight * 100) + "%";
      box.hidden = !$("cmpShowBox").checked;
      cmpSplitFrac = Math.max(0, Math.min(1, (x + w / 2) / a.naturalWidth));
    } else {
      cmpMarkBBox = null;
      $("cmpZoom").disabled = true;
      box.hidden = true;
      cmpSplitFrac = 0.5;
    }

    stack.classList.remove("loading");
    syncSliderFromSplit();
    renderCmpSplit(cmpSplitFrac, false);
    if ($("cmpZoom").checked) applyZoom(cmpMarkBBox);
  };

  a.onload = () => { if (seq === cmpOpenSeq) { loadedA = true; maybeReveal(); } };
  bImg.onload = () => { if (seq === cmpOpenSeq) { loadedB = true; maybeReveal(); } };
  a.onerror = () => { if (seq === cmpOpenSeq) { loadedA = true; maybeReveal(); } };
  bImg.onerror = () => { if (seq === cmpOpenSeq) { loadedB = true; maybeReveal(); } };

  const cleanUrl = api(`/api/jobs/${j.job_id}/files/${i}/image?kind=cleaned`);
  const origUrl = api(`/api/jobs/${j.job_id}/files/${i}/image?kind=original`);
  const sameA = a.getAttribute("src") === origUrl && a.complete && a.naturalWidth > 0;
  const sameB = bImg.getAttribute("src") === cleanUrl && bImg.complete && bImg.naturalWidth > 0;

  $("compare").showModal();

  if (sameB) loadedB = true;
  else bImg.src = cleanUrl;

  if (sameA) loadedA = true;
  else a.src = origUrl;

  if (sameA && sameB) maybeReveal();
}

function applyZoom(b) {
  if (!$("cmpZoom").checked || !b) {
    resetZoom();
    syncSliderFromSplit();
    renderCmpSplit(cmpPeeking ? 0 : cmpSplitFrac, cmpPeeking);
    return;
  }
  const a = $("cmpA");
  const stage = $("cmpStage");
  const stack = $("cmpStack");
  const natW = a.naturalWidth || 1, natH = a.naturalHeight || 1;
  const bw = b[2] || 48;
  const stageW = stage.clientWidth || 720;
  const fitted = Math.min(natW, stageW);
  const s = Math.min(Math.max((0.38 * stageW * natW) / (bw * fitted), 1), 40);
  const targetW = Math.round(fitted * s);
  const targetH = Math.round(targetW * (natH / natW));

  $("compare").classList.add("zoomed");
  stack.style.width = targetW + "px";

  const cx = (b[0] + b[2] / 2) / natW;
  const cy = (b[1] + b[3] / 2) / natH;
  stage.scrollLeft = Math.max(0, Math.round(cx * targetW - stage.clientWidth / 2));
  stage.scrollTop = Math.max(0, Math.round(cy * targetH - stage.clientHeight / 2));

  syncSliderFromSplit();
  renderCmpSplit(cmpPeeking ? 0 : cmpSplitFrac, cmpPeeking);
}

function resetZoom() {
  $("cmpStack").style.width = "";
  $("compare").classList.remove("zoomed");
  $("cmpStage").scrollLeft = 0;
  $("cmpStage").scrollTop = 0;
}

/* ---------- Retry / Manual Dialog ---------- */
let retryCtx = null;   // { jobId, fileIndex, file }
let retryCustom = { x: 0, y: 0, n: 48, initialized: false };
let retryImgReady = false;
const RETRY_ZOOM_STEPS = [0, 1, 2, 4, 6, 8];   // 0 = Fit; >0 = CSS px per image px
let retryZoom = 0;
let retryLastSpot = null;   // { x, y, n } in natural image pixels

function clampCustomSpot(cx, cy, sizeChoice, W, H) {
  const n = Math.max(8, Math.min(Math.round(sizeChoice), W, H));
  const x = Math.round(Math.max(0, Math.min(W - n, cx - n / 2)));
  const y = Math.round(Math.max(0, Math.min(H - n, cy - n / 2)));
  return { x, y, n };
}

function initCustomSpotIfNeeded(W, H) {
  if (retryCustom.initialized || !W || !H) return;
  const f = retryCtx && retryCtx.file;
  const pickChoice = (sz) => (sz >= 72 ? 96 : sz <= 40 ? 36 : 48);
  if (f && f.bbox && f.bbox.length === 4) {
    const [bx, by, bw, bh] = f.bbox;
    const choice = pickChoice(bw);
    $("rCustomSize").value = String(choice);
    const clamped = clampCustomSpot(bx + bw / 2, by + bh / 2, choice, W, H);
    retryCustom = { ...clamped, initialized: true };
  } else {
    const cfg = markConfigFor("usual", W, H);
    const choice = pickChoice(cfg.n);
    $("rCustomSize").value = String(choice);
    const cx = W - cfg.m - cfg.n / 2;
    const cy = H - cfg.m - cfg.n / 2;
    const clamped = clampCustomSpot(cx, cy, choice, W, H);
    retryCustom = { ...clamped, initialized: true };
  }
}

function centerRetryStageOn(normX, normY) {
  const stage = $("rStage"), wrap = $("rImgWrap");
  if (!retryZoom || !wrap.offsetWidth || !wrap.offsetHeight) return;
  const targetLeft = Math.round(normX * wrap.offsetWidth - stage.clientWidth / 2);
  const targetTop = Math.round(normY * wrap.offsetHeight - stage.clientHeight / 2);
  stage.scrollLeft = Math.max(0, Math.min(stage.scrollWidth - stage.clientWidth, targetLeft));
  stage.scrollTop = Math.max(0, Math.min(stage.scrollHeight - stage.clientHeight, targetTop));
}

function centerRetryOnSpot() {
  const img = $("rImg");
  if (!retryImgReady || !img.naturalWidth || !img.naturalHeight || !retryLastSpot) return;
  const cx = (retryLastSpot.x + retryLastSpot.n / 2) / img.naturalWidth;
  const cy = (retryLastSpot.y + retryLastSpot.n / 2) / img.naturalHeight;
  centerRetryStageOn(cx, cy);
}

function setRetryZoom(zoom, focusNorm) {
  const stage = $("rStage"), wrap = $("rImgWrap"), img = $("rImg");
  const prevZoom = retryZoom;
  let anchorX = focusNorm ? focusNorm.x : null;
  let anchorY = focusNorm ? focusNorm.y : null;

  // Preserve current viewport center if zooming without an explicit anchor.
  if (anchorX === null && prevZoom > 0 && wrap.offsetWidth && wrap.offsetHeight) {
    anchorX = (stage.scrollLeft + stage.clientWidth / 2) / wrap.offsetWidth;
    anchorY = (stage.scrollTop + stage.clientHeight / 2) / wrap.offsetHeight;
  } else if (anchorX === null && retryLastSpot && img.naturalWidth && img.naturalHeight) {
    anchorX = (retryLastSpot.x + retryLastSpot.n / 2) / img.naturalWidth;
    anchorY = (retryLastSpot.y + retryLastSpot.n / 2) / img.naturalHeight;
  }

  retryZoom = zoom;
  const zoomed = retryZoom > 0 && retryImgReady && img.naturalWidth > 0;
  stage.classList.toggle("zoomed", zoomed);
  stage.classList.toggle("pixelated", zoomed && retryZoom >= 3);

  if (zoomed) {
    wrap.style.width = Math.round(img.naturalWidth * retryZoom) + "px";
    $("rZoomLabel").textContent = Math.round(retryZoom * 100) + "%";
    if (anchorX !== null && anchorY !== null) centerRetryStageOn(anchorX, anchorY);
  } else {
    wrap.style.width = "";
    stage.scrollLeft = 0;
    stage.scrollTop = 0;
    $("rZoomLabel").textContent = "Fit";
  }

  const idx = RETRY_ZOOM_STEPS.indexOf(retryZoom);
  $("rZoomOut").disabled = !retryImgReady || retryZoom === 0;
  $("rZoomIn").disabled = !retryImgReady || idx === RETRY_ZOOM_STEPS.length - 1;
  $("rZoomFit").disabled = !retryImgReady || retryZoom === 0;
  $("rZoomSpot").disabled = !retryImgReady;
}

function placeRetryOverlay(centerIfZoomed = false) {
  const img = $("rImg"), ovl = $("rOvl");
  const checked = document.querySelector('input[name="rmarkmode"]:checked');
  const mode = checked ? checked.value : "usual";
  const isCustom = mode === "custom";

  $("rCustomSizeWrap").hidden = !isCustom;
  $("rImgWrap").classList.toggle("pickable", isCustom);

  if (!retryImgReady || !img.naturalWidth || !img.naturalHeight) {
    ovl.hidden = true;
    return;
  }
  const W = img.naturalWidth, H = img.naturalHeight;
  $("rImgWrap").style.setProperty("--r-nat-w", W + "px");
  $("rImgWrap").style.setProperty("--r-ratio", String(W / H));
  let x, y, n;
  if (isCustom) {
    initCustomSpotIfNeeded(W, H);
    const sizeChoice = Number($("rCustomSize").value) || 48;
    const clamped = clampCustomSpot(
      retryCustom.x + retryCustom.n / 2,
      retryCustom.y + retryCustom.n / 2,
      sizeChoice, W, H
    );
    retryCustom = { ...clamped, initialized: true };
    ({ x, y, n } = retryCustom);
    const inX = $("rCustomX"), inY = $("rCustomY");
    inX.max = String(Math.max(0, W - n));
    inY.max = String(Math.max(0, H - n));
    if (document.activeElement !== inX) inX.value = String(x);
    if (document.activeElement !== inY) inY.value = String(y);
  } else {
    const cfg = markConfigFor(mode, W, H);
    n = cfg.n;
    x = W - cfg.m - n;
    y = H - cfg.m - n;
  }
  retryLastSpot = { x, y, n };
  ovl.style.left = (x / W * 100) + "%";
  ovl.style.top = (y / H * 100) + "%";
  ovl.style.width = (n / W * 100) + "%";
  ovl.style.height = (n / H * 100) + "%";
  ovl.hidden = false;
  if (centerIfZoomed && retryZoom > 0) centerRetryOnSpot();
}

function initRetryEvents() {
  const wrap = $("rImgWrap");
  const stage = $("rStage");
  const img = $("rImg");
  const dlg = $("manual");

  img.addEventListener("load", () => {
    retryImgReady = true;
    placeRetryOverlay();
    setRetryZoom(retryZoom);
  });

  document.querySelectorAll('input[name="rmarkmode"]').forEach(r =>
    r.addEventListener("change", () => {
      placeRetryOverlay(true);
    }));

  $("rCustomSize").addEventListener("change", () => placeRetryOverlay(false));

  const applyCoordInputs = () => {
    if (!retryImgReady || !img.naturalWidth || !img.naturalHeight) return;
    const W = img.naturalWidth, H = img.naturalHeight;
    const n = Math.max(8, Math.min(Number($("rCustomSize").value) || 48, W, H));
    const nx = Number($("rCustomX").value);
    const ny = Number($("rCustomY").value);
    if (!Number.isFinite(nx) || !Number.isFinite(ny)) return;
    retryCustom = {
      x: Math.round(Math.max(0, Math.min(W - n, nx))),
      y: Math.round(Math.max(0, Math.min(H - n, ny))),
      n,
      initialized: true,
    };
    placeRetryOverlay(false);
  };
  $("rCustomX").addEventListener("input", applyCoordInputs);
  $("rCustomY").addEventListener("input", applyCoordInputs);

  // Zoom toolbar controls.
  $("rZoomIn").addEventListener("click", () => {
    if (!retryImgReady) return;
    const idx = RETRY_ZOOM_STEPS.indexOf(retryZoom);
    const next = RETRY_ZOOM_STEPS[Math.min(RETRY_ZOOM_STEPS.length - 1, idx + 1)];
    setRetryZoom(next);
  });
  $("rZoomOut").addEventListener("click", () => {
    if (!retryImgReady) return;
    const idx = RETRY_ZOOM_STEPS.indexOf(retryZoom);
    const prev = RETRY_ZOOM_STEPS[Math.max(0, idx - 1)];
    setRetryZoom(prev);
  });
  $("rZoomFit").addEventListener("click", () => setRetryZoom(0));
  $("rZoomSpot").addEventListener("click", () => {
    if (!retryImgReady || !retryLastSpot) return;
    const targetZoom = retryLastSpot.n >= 72 ? 4 : 6;
    const cx = (retryLastSpot.x + retryLastSpot.n / 2) / img.naturalWidth;
    const cy = (retryLastSpot.y + retryLastSpot.n / 2) / img.naturalHeight;
    setRetryZoom(targetZoom, { x: cx, y: cy });
  });

  // Ctrl/Cmd + wheel over the preview stage zooms around the pointer.
  stage.addEventListener("wheel", (e) => {
    if (!(e.ctrlKey || e.metaKey) || !retryImgReady || !img.naturalWidth) return;
    e.preventDefault();
    const r = img.getBoundingClientRect();
    const fx = r.width ? Math.max(0, Math.min(1, (e.clientX - r.left) / r.width)) : 0.5;
    const fy = r.height ? Math.max(0, Math.min(1, (e.clientY - r.top) / r.height)) : 0.5;
    const idx = RETRY_ZOOM_STEPS.indexOf(retryZoom);
    const nextIdx = e.deltaY < 0
      ? Math.min(RETRY_ZOOM_STEPS.length - 1, idx + 1)
      : Math.max(0, idx - 1);
    setRetryZoom(RETRY_ZOOM_STEPS[nextIdx], { x: fx, y: fy });
  }, { passive: false });

  // Arrow keys nudge the custom spot by 1 px (Shift + Arrow = 10 px).
  dlg.addEventListener("keydown", (e) => {
    const mode = document.querySelector('input[name="rmarkmode"]:checked');
    if (!mode || mode.value !== "custom" || !retryImgReady) return;
    const tag = e.target && e.target.tagName;
    if (tag === "INPUT" || tag === "SELECT" || tag === "TEXTAREA") return;
    const step = e.shiftKey ? 10 : 1;
    let dx = 0, dy = 0;
    if (e.key === "ArrowLeft") dx = -step;
    else if (e.key === "ArrowRight") dx = step;
    else if (e.key === "ArrowUp") dy = -step;
    else if (e.key === "ArrowDown") dy = step;
    else return;
    e.preventDefault();
    const W = img.naturalWidth, H = img.naturalHeight;
    initCustomSpotIfNeeded(W, H);
    retryCustom = {
      x: Math.max(0, Math.min(W - retryCustom.n, retryCustom.x + dx)),
      y: Math.max(0, Math.min(H - retryCustom.n, retryCustom.y + dy)),
      n: retryCustom.n,
      initialized: true,
    };
    placeRetryOverlay(false);
  });

  dlg.addEventListener("close", () => {
    setRetryZoom(0);
  });

  const pickAt = (e) => {
    const mode = document.querySelector('input[name="rmarkmode"]:checked');
    if (!mode || mode.value !== "custom") return;
    if (!retryImgReady || !img.naturalWidth || !img.naturalHeight) return;
    const r = img.getBoundingClientRect();
    if (!r.width || !r.height) return;
    const px = (e.clientX - r.left) / r.width * img.naturalWidth;
    const py = (e.clientY - r.top) / r.height * img.naturalHeight;
    const sizeChoice = Number($("rCustomSize").value) || 48;
    retryCustom = {
      ...clampCustomSpot(px, py, sizeChoice, img.naturalWidth, img.naturalHeight),
      initialized: true,
    };
    placeRetryOverlay(false);
  };

  let picking = false;
  wrap.addEventListener("pointerdown", (e) => {
    const mode = document.querySelector('input[name="rmarkmode"]:checked');
    if (!mode || mode.value !== "custom") return;
    if (e.button !== 0 && e.pointerType === "mouse") return;
    e.preventDefault();
    picking = true;
    wrap.setPointerCapture(e.pointerId);
    pickAt(e);
  });
  wrap.addEventListener("pointermove", (e) => {
    if (!picking) return;
    pickAt(e);
  });
  const endPick = () => { picking = false; };
  wrap.addEventListener("pointerup", endPick);
  wrap.addEventListener("pointercancel", endPick);

  $("mGo").addEventListener("click", async () => {
    if (!retryCtx) return;
    const { jobId, fileIndex, file } = retryCtx;
    const errEl = $("manualErr");
    errEl.hidden = true;
    errEl.textContent = "";

    const btn = $("mGo");
    btn.disabled = true;
    btn.textContent = "Trying…";
    const reenable = (msg) => {
      if (!offline) btn.disabled = false;
      btn.textContent = "Try again";
      if (msg) {
        errEl.textContent = msg;
        errEl.hidden = false;
      }
    };

    const mode = document.querySelector('input[name="rmarkmode"]:checked').value;
    let customRect = null;
    if (mode === "custom") {
      if (!retryImgReady || !img.naturalWidth || !img.naturalHeight) {
        reenable("Wait for the preview image to load before placing a custom spot.");
        return;
      }
      initCustomSpotIfNeeded(img.naturalWidth, img.naturalHeight);
      customRect = [
        Math.max(0, Math.round(retryCustom.x)),
        Math.max(0, Math.round(retryCustom.y)),
        Math.max(8, Math.round(retryCustom.n)),
        Math.max(8, Math.round(retryCustom.n)),
      ];
    }

    let blob;
    try {
      const r = await jfetch(api(`/api/jobs/${jobId}/files/${fileIndex}/image?kind=original`));
      if (!r.ok) {
        reenable(await readErrorMessage(r, "Could not load the original image for retry."));
        return;
      }
      blob = await r.blob();
    } catch (e) {
      reenable("Could not reach wmr to load the original image.");
      return;
    }

    const o = Object.assign(modeOptions("rmarkmode", customRect), {
      denoise: $("rdenoise").value,
      keepProvenance: $("keepprov").checked,
    });
    const fd = new FormData();
    fd.append("files", blob, file.name);
    fd.append("options", JSON.stringify(o));

    try {
      const r = await jfetch(api("/api/jobs"), { method: "POST", body: fd });
      if (!r.ok) {
        reenable(await readErrorMessage(r, "Upload rejected."));
        return;
      }
    } catch (e) {
      reenable("Upload failed because wmr could not be reached.");
      return;
    }
    $("manual").close();
    await refreshJobs();
    startPolling();
  });
}

function openRetry(jobId, fileIndex, file) {
  retryCtx = { jobId, fileIndex, file };
  retryCustom = { x: 0, y: 0, n: 48, initialized: false };
  retryLastSpot = null;

  $("manualTitle").textContent = file.name;
  $("manualErr").hidden = true;
  $("manualErr").textContent = "";
  $("mGo").disabled = false;
  $("mGo").textContent = "Try again";

  if (file.outcome === "removed") {
    $("manualIntro").textContent =
      "Re-run this image with a different watermark spot or cleanup setting. " +
      "The dashed outline shows where your choice will erase.";
    $("manualSub").hidden = true;
    $("manualFooterNote").hidden = true;
  } else {
    $("manualIntro").textContent =
      "No watermark was found in this file. If you can spot a diamond-shaped " +
      "mark in the bottom-right corner, say which it looks like and we will try again. " +
      "The dashed outline shows where your choice will erase.";
    $("manualSub").hidden = false;
    $("manualFooterNote").hidden = false;
  }

  document.querySelector('input[name="rmarkmode"][value="usual"]').checked = true;
  $("rdenoise").value = $("denoise").value;
  $("rCustomSizeWrap").hidden = true;
  $("rCustomX").value = "";
  $("rCustomY").value = "";
  $("rOvl").hidden = true;

  const img = $("rImg");
  const origUrl = api(`/api/jobs/${jobId}/files/${fileIndex}/image?kind=original`);
  const sameImg = img.getAttribute("src") === origUrl && img.complete && img.naturalWidth > 0;
  retryImgReady = sameImg;
  setRetryZoom(0);

  $("manual").showModal();

  if (sameImg) {
    placeRetryOverlay();
    setRetryZoom(0);
  } else {
    img.src = origUrl;
  }
}

let locationDismissed = false;
let cliBusy = false;

function renderMacosApp(ma) {
  const locBar = $("locationNotice");
  const cliBar = $("cliBar");
  if (!ma) {
    locBar.hidden = true;
    cliBar.hidden = true;
    return;
  }

  if (!ma.in_applications && !locationDismissed) {
    if (ma.location === "disk_image") {
      $("locationText").textContent =
        "wmr is running from a disk image. Drag wmr.app into your Applications folder before using it or installing the Terminal command.";
    } else if (ma.location === "translocated") {
      $("locationText").textContent =
        "wmr is running from a temporary macOS location. Move wmr.app to your Applications folder so the Terminal command works reliably.";
    } else {
      $("locationText").textContent =
        "wmr is running outside your Applications folder. Move wmr.app to Applications before installing the Terminal command so moving it later will not break the link.";
    }
    locBar.hidden = false;
  } else {
    locBar.hidden = true;
  }

  const installBtn = $("cliInstall");
  const uninstallBtn = $("cliUninstall");
  const text = $("cliText");
  const linkPath = ma.cli_link || "/usr/local/bin/wmr";

  installBtn.hidden = true;
  uninstallBtn.hidden = true;
  installBtn.disabled = cliBusy || offline;
  uninstallBtn.disabled = cliBusy || offline;

  if (!ma.in_applications) {
    if (ma.cli_status === "outdated" || ma.cli_status === "broken") {
      text.textContent = "Terminal command link points elsewhere; move wmr.app to Applications to update it.";
      uninstallBtn.hidden = false;
    } else {
      text.textContent = "Move wmr.app to Applications to install the wmr Terminal command.";
    }
  } else if (ma.cli_status === "current") {
    text.textContent = `Terminal command installed at ${linkPath}.`;
    uninstallBtn.hidden = false;
  } else if (ma.cli_status === "outdated") {
    text.textContent = `Terminal command at ${linkPath} points to another copy of wmr.`;
    installBtn.textContent = "Update CLI link";
    installBtn.hidden = false;
    uninstallBtn.hidden = false;
  } else if (ma.cli_status === "broken") {
    text.textContent = `Terminal command at ${linkPath} is broken.`;
    installBtn.textContent = "Repair CLI link";
    installBtn.hidden = false;
    uninstallBtn.hidden = false;
  } else if (ma.cli_status === "conflict") {
    text.textContent = `${linkPath} is already used by another tool (not replaced automatically).`;
  } else {
    text.textContent = "Terminal command not installed.";
    installBtn.textContent = "Install CLI command";
    installBtn.hidden = false;
  }
  cliBar.hidden = false;
}

async function runCliLinkAction(action) {
  if (offline || cliBusy) return;
  cliBusy = true;
  $("cliInstall").disabled = true;
  $("cliUninstall").disabled = true;
  $("cliMsg").hidden = true;
  $("cliMsg").textContent = "";
  try {
    const r = await jfetch(api("/api/macos/cli-link"), {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ action }),
    });
    if (!r.ok) {
      const msg = await readErrorMessage(r, `Could not ${action} CLI command.`);
      $("cliMsg").textContent = msg;
      $("cliMsg").hidden = false;
      return;
    }
    const data = await r.json();
    cliBusy = false;
    if (data.macos_app) renderMacosApp(data.macos_app);
    if (data.ok && data.message) {
      announce(data.message);
    }
  } catch (e) {
    /* offline banner already up */
  } finally {
    cliBusy = false;
    $("cliInstall").disabled = offline;
    $("cliUninstall").disabled = offline;
  }
}

$("locationDismiss").addEventListener("click", () => {
  locationDismissed = true;
  $("locationNotice").hidden = true;
});
$("cliInstall").addEventListener("click", () => runCliLinkAction("install"));
$("cliUninstall").addEventListener("click", () => runCliLinkAction("uninstall"));

init();
