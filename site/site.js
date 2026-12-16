// The Speed tab, on the web: the Deck's own sums (libs/spool_core/Units, KeyMath) on a stored speed in cents, a
// ruler at +/-16 %, STEP on the 1 %, semitone and key grids, and, when the page has a clip, the clip played at that
// speed. AudioBufferSourceNode.playbackRate resamples, so pitch follows the speed: the same idea as TAPE.
(() => {
  const deck = document.getElementById("try");
  const $ = (id) => document.getElementById(id);
  const SOURCE = Number(deck.dataset.bpm || 140);
  const RANGE = 16;                                   // the ruler's +/- percent
  const MIN_CENTS = 1200 * Math.log2(1 - RANGE / 100);
  const MAX_CENTS = 1200 * Math.log2(1 + RANGE / 100);
  const NAMES = ["C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"];
  const KEY = { pc: 9, camelot: 8 };                  // A min (8A)
  const reduceMotion = matchMedia("(prefers-reduced-motion: reduce)").matches;

  let cents = 0;
  let grid = "semi";
  let mode = "tape";

  const sign = (v, digits) => (v > 0 ? "+" : v < 0 ? "-" : "") + Math.abs(v).toFixed(digits);
  const ratioOf = (c) => Math.pow(2, c / 1200);
  const clamp = (c) => Math.min(MAX_CENTS, Math.max(MIN_CENTS, c));

  function keyReading(c) {
    const n = Math.round(c / 100);
    const rest = c - 100 * n;
    const pc = (((KEY.pc + n) % 12) + 12) % 12;
    let cam = (((KEY.camelot - 1 + 7 * n) % 12) + 12) % 12 + 1;
    const name = `${NAMES[pc]} min (${cam}A)`;
    return Math.abs(rest) < 0.05 ? `${name} exactly` : `${name} ${sign(rest, 1)} c`;
  }

  // ---- the ruler's ticks: one per percent, labels where the window puts them ----
  const ticks = $("ticks");
  for (let p = -RANGE; p <= RANGE; p += 1) {
    const x = ((p + RANGE) / (2 * RANGE)) * 100;
    const labelled = [-16, -10, -5, 0, 5, 10, 16].includes(p);
    const tick = document.createElement("i");
    tick.style.left = `${x}%`;
    if (labelled) tick.className = "major";
    ticks.append(tick);
    if (labelled) {
      const label = document.createElement("b");
      label.style.left = `${x}%`;
      label.textContent = p > 0 ? `+${p}` : `${p}`;
      if (Math.abs(p) === 5) label.className = "minor-label";
      ticks.append(label);
    }
  }

  // ---- drawing ----
  function render() {
    const r = ratioOf(cents);
    const pct = (r - 1) * 100;
    $("result").textContent = (SOURCE * r).toFixed(3);
    $("pct").textContent = sign(pct, 3);
    $("st").textContent = sign(cents / 100, 3);
    $("cents").textContent = sign(cents, 2);
    $("ratio").textContent = r.toFixed(6);
    $("key").textContent = keyReading(cents);
    const x = ((pct + RANGE) / (2 * RANGE)) * 100;
    $("thumb").style.left = `${x}%`;
    $("thumb-value").style.left = `${Math.min(94, Math.max(6, x))}%`;
    $("thumb-value").textContent = `${sign(pct, 3)} %`;
    const thumb = $("thumb");
    thumb.setAttribute("aria-valuenow", pct.toFixed(3));
    thumb.setAttribute("aria-valuetext", `${sign(pct, 3)} %, ${(SOURCE * r).toFixed(3)} BPM, ${keyReading(cents)}`);
    const status = $("status");
    const badge = (strong, rest) => {
      const b = document.createElement("strong");
      b.textContent = strong;
      status.replaceChildren(b, document.createTextNode(rest));
    };
    if (mode === "thru") status.textContent = `FL is at ${SOURCE.toFixed(3)}. Nothing is processed: the strip is a calculator.`;
    else if (Math.abs(cents) < 0.005) badge("1.00x", "LOCKED");
    else badge("TRUE VARISPEED", `${cents > 0 ? "faster, on a loop" : "slower, falling behind"} at ${r.toFixed(4)}x`);
    audio.follow();
  }

  function setCents(c) {
    cents = clamp(c);
    render();
  }

  // One step on the grid from where the speed is, as the window's STEP buttons do: a speed on the grid moves a
  // whole step; one off it lands on it.
  function step(direction) {
    if (grid === "pct") {
      const pct = (ratioOf(cents) - 1) * 100;
      const onGrid = Math.abs(pct - Math.round(pct)) < 1e-6;
      const target = onGrid ? Math.round(pct) + direction : direction > 0 ? Math.ceil(pct) : Math.floor(pct);
      setCents(1200 * Math.log2(1 + target / 100));
    } else {
      const semis = cents / 100;
      const onGrid = Math.abs(semis - Math.round(semis)) < 1e-6;
      const target = onGrid ? Math.round(semis) + direction : direction > 0 ? Math.ceil(semis) : Math.floor(semis);
      setCents(100 * target);
    }
  }

  // ---- controls ----
  deck.querySelectorAll("[data-step]").forEach((b) => b.addEventListener("click", () => step(Number(b.dataset.step))));
  deck.querySelectorAll("[data-grid]").forEach((b) =>
    b.addEventListener("click", () => {
      grid = b.dataset.grid;
      deck.querySelectorAll("[data-grid]").forEach((o) => {
        o.classList.toggle("pill-on", o === b);
        o.setAttribute("aria-pressed", String(o === b));
      });
    })
  );
  deck.querySelectorAll("[data-mode]").forEach((b) =>
    b.addEventListener("click", () => {
      mode = b.dataset.mode;
      deck.querySelectorAll("[data-mode]").forEach((o) => {
        o.classList.toggle("pill-on", o === b);
        o.setAttribute("aria-pressed", String(o === b));
      });
      render();
    })
  );

  const track = $("track");
  const fromPointer = (e) => {
    const box = track.getBoundingClientRect();
    const pct = ((e.clientX - box.left) / box.width) * 2 * RANGE - RANGE;
    return 1200 * Math.log2(1 + Math.max(-RANGE, Math.min(RANGE, pct)) / 100);
  };
  track.addEventListener("pointerdown", (e) => {
    track.setPointerCapture(e.pointerId);
    setCents(fromPointer(e));
    $("thumb").focus({ preventScroll: true });
  });
  track.addEventListener("pointermove", (e) => {
    if (track.hasPointerCapture(e.pointerId)) setCents(fromPointer(e));
  });
  $("ruler").addEventListener("wheel", (e) => {
    e.preventDefault();
    step(e.deltaY < 0 ? 1 : -1);
  }, { passive: false });
  $("thumb").addEventListener("keydown", (e) => {
    const fine = e.shiftKey;
    if (e.key === "ArrowRight" || e.key === "ArrowUp") fine ? setCents(cents + 5) : step(1);
    else if (e.key === "ArrowLeft" || e.key === "ArrowDown") fine ? setCents(cents - 5) : step(-1);
    else if (e.key === "Home") setCents(0);
    else return;
    e.preventDefault();
  });

  // ---- the clip: optional, played at the speed (TAPE) or at 1.00x (THRU) ----
  const audio = {
    ctx: null, buffer: null, node: null, gain: null, playing: false,
    async load(url) {
      const response = await fetch(url);
      if (!response.ok) throw new Error(`${url}: ${response.status}`);
      this.data = await response.arrayBuffer();
    },
    async start() {
      this.ctx = this.ctx || new AudioContext();
      if (!this.buffer) this.buffer = await this.ctx.decodeAudioData(this.data);
      this.gain = this.ctx.createGain();
      this.gain.gain.value = 0.9;
      this.gain.connect(this.ctx.destination);
      this.node = this.ctx.createBufferSource();
      this.node.buffer = this.buffer;
      this.node.loop = true;
      this.node.playbackRate.value = this.rate();
      this.node.connect(this.gain);
      this.node.start();
      this.playing = true;
    },
    stop() {
      if (this.node) this.node.stop();
      this.node = null;
      this.playing = false;
    },
    rate() { return mode === "thru" ? 1 : ratioOf(cents); },
    // An 80 ms glide, as the Deck's default.
    follow() {
      if (this.node) this.node.playbackRate.setTargetAtTime(this.rate(), this.ctx.currentTime, 0.08 / 3);
    },
  };
  const clip = deck.dataset.clip;
  if (clip) {
    audio.load(clip).then(() => {
      const play = $("play");
      play.hidden = false;
      $("clip-note").textContent = "Press Play the clip and move the speed: it plays faster and higher, slower and lower, as tape does. In THRU it plays as it is.";
      play.addEventListener("click", async () => {
        if (audio.playing) audio.stop();
        else await audio.start();
        play.textContent = audio.playing ? "Stop the clip" : "Play the clip";
        play.classList.toggle("pill-on", audio.playing);
      });
    }).catch(() => {});
  }

  // ---- the one moment: the speed glides from 140 to 150 when the page opens, as the window's glide does ----
  const target = 1200 * Math.log2(150 / 140);
  if (reduceMotion) {
    setCents(target);
  } else {
    const t0 = performance.now();
    const glide = (now) => {
      const x = Math.min(1, (now - t0 - 500) / 1400);
      const e = x <= 0 ? 0 : 1 - Math.pow(1 - x, 3);
      setCents(e * target);
      if (x < 1) requestAnimationFrame(glide);
    };
    render();
    requestAnimationFrame(glide);
  }

  // ---- the four tabs' pictures ----
  const shots = {
    hero: ["Speed: the two tempos, the same speed in every unit, the key and what it becomes, STEP and the ruler.", "The Speed tab in TAPE on a four-bar loop at 140 to 150 BPM."],
    live: ["Live: where the read head is, the lookahead, the loop, and the gestures Stop, Dip, Bend and Return.", "The Live tab: the read head 4.05 s behind the newest input on a 6.86 s loop, with the gestures."],
    print: ["Print: PRINT ON EXPORT, the drop zone for a file, and the prints as tiles to drag out.", "The Print tab: PRINT ON EXPORT armed at 150 BPM and one export print listed."],
    settings: ["Settings: what is set once and left, with the export role, the print format and the latency.", "The Settings tab: the set-once options in two columns."],
  };
  const tabs = document.querySelectorAll("[data-shot]");
  tabs.forEach((b) =>
    b.addEventListener("click", () => {
      const [text, alt] = shots[b.dataset.shot];
      $("tab-img").src = `img/deck-${b.dataset.shot}.png`;
      $("tab-img").alt = alt;
      $("tab-text").textContent = text;
      tabs.forEach((o) => {
        o.classList.toggle("pill-on", o === b);
        o.setAttribute("aria-selected", String(o === b));
      });
    })
  );
})();
