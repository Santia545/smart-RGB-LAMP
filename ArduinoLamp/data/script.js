const lampStatus = {
    on: true,
    red: 255,
    green: 255,
    blue: 255,
    brightness: 255,
    effect: "static",
    rainbowSpeed: 10,
    breatheSpeed: 10,
    microphoneSensitivity: 30,
    clapThreshold: 265,
    microphoneGain: 10,
    clapEnabled: false,
    pulseBpm: 60,
    pulseSoft: true,
    candleFlicker: true,
    colorTemperatureEnabled: false,
    colorTemperature: 6500,
    sequence: [
        { color: "#ff0000", seconds: 10 },
        { color: "#ffffff", seconds: 10 },
        { color: "#00ff00", seconds: 10 }
    ]
};

const effectButtons = {
    rainbow: "rainbow",
    colorSequence: "colorSequence",
    breathe: "breathe",
    audio: "audio",
    pulse: "pulse",
    candle: "candle"
};
let sendQueue = Promise.resolve();
let statusPollFailed = false;

const rgbToHex = (red, green, blue) =>
    "#" + [red, green, blue].map(value => value.toString(16).padStart(2, "0")).join("");

function setConnectionStatus(message, failed = false) {
    const status = document.getElementById("connectionStatus");
    if (status) {
        status.textContent = message;
        status.classList.toggle("error", failed);
    }
}

function buildLampFormData() {
    const form = new URLSearchParams();
    form.set("on", lampStatus.on ? "1" : "0");
    form.set("red", lampStatus.red);
    form.set("green", lampStatus.green);
    form.set("blue", lampStatus.blue);
    form.set("brightness", lampStatus.brightness);
    form.set("effect", lampStatus.effect);
    form.set("rainbowSpeed", lampStatus.rainbowSpeed);
    form.set("breatheSpeed", lampStatus.breatheSpeed);
    form.set("microphoneSensitivity", lampStatus.microphoneSensitivity);
    form.set("clapThreshold", lampStatus.clapThreshold);
    form.set("microphoneGain", lampStatus.microphoneGain);
    form.set("clapEnabled", lampStatus.clapEnabled ? "1" : "0");
    form.set("pulseBpm", lampStatus.pulseBpm);
    form.set("pulseSoft", lampStatus.pulseSoft ? "1" : "0");
    form.set("candleFlicker", lampStatus.candleFlicker ? "1" : "0");
    form.set("colorTemperatureEnabled", lampStatus.colorTemperatureEnabled ? "1" : "0");
    form.set("colorTemperature", lampStatus.colorTemperature);
    form.set("sequence", lampStatus.sequence
        .map(step => `${step.color.substring(1)}:${step.seconds}`)
        .join(","));
    return form;
}

function sendDataToEsp() {
    const body = buildLampFormData();
    sendQueue = sendQueue.then(async () => {
        const response = await fetch("/changeLampStatus", {
            method: "POST",
            headers: { "Content-Type": "application/x-www-form-urlencoded" },
            body
        });
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        setConnectionStatus("Conectado");
    }).catch(error => {
        console.error("No se pudo actualizar la lámpara:", error);
        setConnectionStatus(`Error al enviar cambios: ${error.message}`, true);
    });
    return sendQueue;
}

function setActiveEffect(effect) {
    lampStatus.effect = effect;
    for (const [mode, buttonId] of Object.entries(effectButtons)) {
        document.getElementById(buttonId)?.classList.toggle("active", mode === effect);
    }
    sendDataToEsp();
}

function showPanelTab(tabClass, title) {
    const panel = document.querySelector(".panel");
    for (const child of panel.children) {
        if (child.tagName === "P") {
            child.textContent = title;
        } else {
            child.style.display = "none";
        }
    }
    document.querySelector(`.${tabClass}`).style.display = "flex";
}

function renderPowerState() {
    const button = document.getElementById("power-button");
    button.classList.toggle("active", lampStatus.on);
    button.querySelector("span").textContent = lampStatus.on ? "APAGAR" : "ENCENDER";
    document.querySelector(".led-stripe").style.visibility = lampStatus.on ? "visible" : "hidden";
}

function onBrightnessInput(event) {
    const value = Number(event.target.value);
    document.querySelector(".led-stripe").style.opacity = value / 255;
}

function onBrightnessChange(event) {
    lampStatus.brightness = Number(event.target.value);
    sendDataToEsp();
}

function onPowerButtonClick(event) {
    lampStatus.on = !lampStatus.on;
    renderPowerState();
    sendDataToEsp();
}

function onRGBButtonClick() {
    setActiveEffect("static");
    showPanelTab("rgb-tab", "Selecciona un color para la lampara RGB");
}

function updateColorUI(value, updateDevice = true) {
    const red = parseInt(value.substring(1, 3), 16);
    const green = parseInt(value.substring(3, 5), 16);
    const blue = parseInt(value.substring(5, 7), 16);
    document.getElementById("colorValue").value = value;
    document.getElementById("colorInput").value = value;
    document.getElementById("redSlider").value = red;
    document.getElementById("greenSlider").value = green;
    document.getElementById("blueSlider").value = blue;
    document.getElementById("colorInput").style.boxShadow = `${value} 0 0 10px 0`;
    document.querySelector(".led-stripe").style.backgroundImage =
        `repeating-linear-gradient(to right, ${value}, ${value} 15px, transparent 15px, transparent 20px)`;

    if (updateDevice) {
        lampStatus.red = red;
        lampStatus.green = green;
        lampStatus.blue = blue;
        sendDataToEsp();
    }
}

function onColorChange(event) {
    updateColorUI(event.target.value);
}

function updateColorFromSliders(updateDevice) {
    const value = rgbToHex(
        Number(document.getElementById("redSlider").value),
        Number(document.getElementById("greenSlider").value),
        Number(document.getElementById("blueSlider").value)
    );
    updateColorUI(value, updateDevice);
}

function onRedInput() {
    updateColorFromSliders(false);
}

function onGreenInput() {
    updateColorFromSliders(false);
}

function onBlueInput() {
    updateColorFromSliders(false);
}

function onRedChange() {
    updateColorFromSliders(true);
}

function onGreenChange() {
    updateColorFromSliders(true);
}

function onBlueChange() {
    updateColorFromSliders(true);
}

function onHexInputChange(event) {
    let value = event.target.value.replace(/[^#a-fA-F0-9]/g, "");
    if (!value.startsWith("#")) {
        value = `#${value}`;
    }
    value = value.substring(0, 7);
    event.target.value = value;
    if (/^#[0-9A-Fa-f]{6}$/.test(value)) {
        updateColorUI(value);
    }
}

function onImgButtonClick() {
    setActiveEffect("static");
    showPanelTab("image-tab", "Sube una imagen y despues selecciona el color deseado");
}

function onImageDrop(event) {
    event.preventDefault();
    const fileInput = document.getElementById("imageInput");
    if (event.dataTransfer.files.length > 0) {
        fileInput.files = event.dataTransfer.files;
        fileInput.dispatchEvent(new Event("change"));
    }
}

function loadImage(event) {
    const file = event.target.files[0];
    if (!file) return;

    const canvas = document.getElementById("imageCanvas");
    const context = canvas.getContext("2d");
    const imageUrl = URL.createObjectURL(file);
    const image = new Image();
    canvas.style.display = "block";
    image.onload = () => {
        canvas.width = image.width;
        canvas.height = image.height;
        context.drawImage(image, 0, 0);
        canvas.onclick = clickEvent => {
            const rect = canvas.getBoundingClientRect();
            const x = Math.floor((clickEvent.clientX - rect.left) * canvas.width / rect.width);
            const y = Math.floor((clickEvent.clientY - rect.top) * canvas.height / rect.height);
            const pixel = context.getImageData(x, y, 1, 1).data;
            updateColorUI(rgbToHex(pixel[0], pixel[1], pixel[2]));
            showPanelTab("rgb-tab", "Selecciona un color para la lampara RGB");
            URL.revokeObjectURL(imageUrl);
        };
    };
    image.onerror = () => {
        URL.revokeObjectURL(imageUrl);
        setConnectionStatus("No se pudo abrir la imagen seleccionada", true);
    };
    image.src = imageUrl;
}

function onRainbowButtonClick(event) {
    showPanelTab("rainbow-tab", "Configura la velocidad del efecto arcoiris");
    setActiveEffect(lampStatus.effect === "rainbow" ? "static" : "rainbow");
}

function onColorSequenceButtonClick() {
    showPanelTab("color-sequence-tab", "Secuencia de colores: ordena los colores y ajusta su duracion");
    setActiveEffect(lampStatus.effect === "colorSequence" ? "static" : "colorSequence");
}

function onBreatheButtonClick() {
    showPanelTab("breathe-tab", "Configura la velocidad del efecto de respiracion");
    setActiveEffect(lampStatus.effect === "breathe" ? "static" : "breathe");
}

function onAudioButtonClick() {
    showPanelTab("audio-tab", "Configura la sensibilidad del microfono");
    setActiveEffect(lampStatus.effect === "audio" ? "static" : "audio");
    drawFftChart();
    pollAudioAnalysis(true);
}

function onRainbowSpeedChange(event) {
    lampStatus.rainbowSpeed = Number(event.target.value);
    sendDataToEsp();
}

function onBreatheSpeedChange(event) {
    lampStatus.breatheSpeed = Number(event.target.value);
    sendDataToEsp();
}

function onClapSwitchChange(event) {
    lampStatus.clapEnabled = event.target.checked;
    document.getElementById("clapVolumeSlider").disabled = !lampStatus.clapEnabled;
    sendDataToEsp();
}

function onClapVolumeChange(event) {
    lampStatus.clapThreshold = Number(event.target.value);
    sendDataToEsp();
}

function onMicGainChange(event) {
    lampStatus.microphoneGain = Math.round(Number(event.target.value) * 10);
    document.getElementById("output").value = `x${Number(event.target.value).toFixed(1)}`;
    sendDataToEsp();
}

function onMicSensitivityChange(event) {
    lampStatus.microphoneSensitivity = Number(event.target.value);
    sendDataToEsp();
}

async function calibrateClapVolume() {
    const status = document.getElementById("calibrationStatus");
    const button = document.getElementById("calibrateButton");
    button.disabled = true;
    status.value = "Midiendo ruido ambiente...";
    try {
        const response = await fetch("/calibrateAudio", { method: "POST" });
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        await pollCalibrationStatus();
    } catch (error) {
        console.error("No se pudo calibrar el microfono:", error);
        status.value = `Error: ${error.message}`;
        button.disabled = false;
    }
}

async function pollCalibrationStatus() {
    const statusOutput = document.getElementById("calibrationStatus");
    const button = document.getElementById("calibrateButton");
    const response = await fetch("/calibrationStatus");
    if (!response.ok) {
        throw new Error(`HTTP ${response.status}`);
    }
    const result = await response.json();
    if (result.status === "running") {
        await new Promise(resolve => window.setTimeout(resolve, 300));
        return pollCalibrationStatus();
    }
    if (result.status !== "complete") {
        throw new Error("La calibracion no se completo");
    }
    lampStatus.clapThreshold = result.threshold;
    document.getElementById("clapVolumeSlider").value = result.threshold;
    statusOutput.value = `Umbral calibrado: ${result.threshold}`;
    button.disabled = false;
    sendDataToEsp();
}

// ---------------------------------------------------------------------------
// Clap analysis (FFT) and microphone FIR filter
// ---------------------------------------------------------------------------

const FFT_SERIES = [
    { key: "template", label: "Aplauso grabado", colorVar: "--series-template", dashed: false },
    { key: "event", label: "Ultimo sonido", colorVar: "--series-event", dashed: false },
    { key: "filter", label: "Respuesta del filtro", colorVar: "--series-filter", dashed: true }
];
const CHART_MIN_DB = -80;
const CHART_MARGIN = { left: 44, right: 14, top: 10, bottom: 24 };
const BAND_FILTERS = ["bandpass", "bandstop"];

const audioAnalysis = {
    data: null,
    signature: "",
    hoverBin: null,
    geometry: null,
    controlsLoaded: false,
    recording: false,
    pollInFlight: false,
    pollFailed: false
};

const sleep = milliseconds => new Promise(resolve => window.setTimeout(resolve, milliseconds));

function setStatusOutput(id, message, failed = false) {
    const output = document.getElementById(id);
    output.value = message;
    output.classList.toggle("error", failed);
}

function isAudioTabVisible() {
    return document.querySelector(".audio-tab").style.display === "flex";
}

async function fetchAudioAnalysis() {
    const response = await fetch("/audioAnalysis");
    if (!response.ok) {
        throw new Error(`HTTP ${response.status}`);
    }
    return response.json();
}

async function pollAudioAnalysis(force = false) {
    if (audioAnalysis.pollInFlight || (!force && !isAudioTabVisible())) return;
    audioAnalysis.pollInFlight = true;
    try {
        applyAudioAnalysis(await fetchAudioAnalysis());
        audioAnalysis.pollFailed = false;
    } catch (error) {
        if (!audioAnalysis.pollFailed) {
            console.error("No se pudo leer el analisis de audio:", error);
            audioAnalysis.pollFailed = true;
        }
    } finally {
        audioAnalysis.pollInFlight = false;
    }
}

function seriesValues(data, key) {
    if (!data) return null;
    if (key === "template") return data.template;
    if (key === "event") return data.event ? data.event.spectrum : null;
    return data.filter.type === "none" ? null : data.filterResponse;
}

function applyAudioAnalysis(data) {
    audioAnalysis.data = data;
    if (!audioAnalysis.controlsLoaded) {
        populateAudioControls(data);
        audioAnalysis.controlsLoaded = true;
    }

    const signature = [
        data.event ? data.event.id : 0,
        data.templateValid,
        data.templateFilterMatches,
        data.filter.type,
        data.filter.frequency,
        data.filter.upper,
        data.minimumSimilarity
    ].join("|");
    if (signature === audioAnalysis.signature) return;
    audioAnalysis.signature = signature;

    renderLegendAvailability();
    drawFftChart();
    document.getElementById("clapEventSummary").value = describeClapEvent(data);
    if (!audioAnalysis.recording) {
        renderTemplateStatus(data);
    }
}

function populateAudioControls(data) {
    document.getElementById("filterType").value = data.filter.type;
    document.getElementById("filterFrequency").value = data.filter.frequency;
    document.getElementById("filterUpper").value = data.filter.upper;
    document.getElementById("clapSimilaritySlider").value = data.minimumSimilarity;
    document.getElementById("clapSimilarityValue").value = `${data.minimumSimilarity}%`;
    updateFilterInputs();
}

function renderTemplateStatus(data) {
    if (!data.templateValid) {
        setStatusOutput("clapRecordStatus",
            "Sin aplauso grabado: por ahora solo se usa la duracion del sonido para reconocerlo.");
    } else if (!data.templateFilterMatches) {
        setStatusOutput("clapRecordStatus",
            "El aplauso se grabo con otro filtro; vuelve a grabarlo para que la comparacion sea precisa.", true);
    } else {
        setStatusOutput("clapRecordStatus", "Aplauso de referencia guardado.");
    }
}

function describeClapEvent(data) {
    const event = data.event;
    if (!event) {
        return "Aplaude cerca del microfono para ver su espectro.";
    }
    switch (event.verdict) {
        case "template":
            return "✓ Aplauso grabado como referencia.";
        case "clap": {
            let message = event.similarity >= 0
                ? `✓ Aplauso reconocido: similitud ${event.similarity}% (minimo ${data.minimumSimilarity}%), ${event.durationMs} ms.`
                : `✓ Sonido corto detectado (${event.durationMs} ms). Graba un aplauso para comparar tambien el espectro.`;
            if (event.turnedOff) {
                message += " La lampara se apago.";
            } else if (!lampStatus.clapEnabled) {
                message += " Activa \"Apagar con Aplauso\" para que apague la lampara.";
            }
            return message;
        }
        case "spectrum":
            return `✕ Ignorado: el espectro no se parece al aplauso (similitud ${event.similarity}%, minimo ${data.minimumSimilarity}%).`;
        case "tooLong":
            return `✕ Ignorado: el sonido duro demasiado para ser un aplauso (${event.durationMs} ms, maximo ${data.maxClapMs} ms).`;
        default:
            return "";
    }
}

function buildFftLegend() {
    const legend = document.getElementById("fftLegend");
    const styles = getComputedStyle(legend.closest(".fft-chart"));
    for (const series of FFT_SERIES) {
        const item = document.createElement("li");
        item.dataset.series = series.key;
        const key = document.createElement("span");
        key.className = series.dashed ? "line-key dashed" : "line-key";
        key.style.color = styles.getPropertyValue(series.colorVar).trim();
        const label = document.createElement("span");
        label.textContent = series.label;
        item.append(key, label);
        legend.appendChild(item);
    }
}

function renderLegendAvailability() {
    for (const series of FFT_SERIES) {
        const item = document.querySelector(`#fftLegend li[data-series="${series.key}"]`);
        item?.classList.toggle("unavailable", !seriesValues(audioAnalysis.data, series.key));
    }
}

function formatHz(hz) {
    return hz >= 1000 ? `${Number((hz / 1000).toFixed(1))}k` : `${Math.round(hz)}`;
}

function drawFftChart() {
    const canvas = document.getElementById("fftChart");
    const width = canvas.clientWidth;
    const height = canvas.clientHeight;
    if (width === 0 || height === 0) return;  // Tab hidden; redrawn when shown.

    const styles = getComputedStyle(canvas.closest(".fft-chart"));
    const color = name => styles.getPropertyValue(name).trim();
    const ratio = window.devicePixelRatio || 1;
    canvas.width = Math.round(width * ratio);
    canvas.height = Math.round(height * ratio);
    const context = canvas.getContext("2d");
    context.setTransform(ratio, 0, 0, ratio, 0, 0);
    context.clearRect(0, 0, width, height);

    const data = audioAnalysis.data;
    const sampleRate = data ? data.sampleRate : 8000;
    const fftSize = data ? data.fftSize : 256;
    const nyquist = sampleRate / 2;
    const binHz = sampleRate / fftSize;
    const bins = fftSize / 2;
    const plotWidth = width - CHART_MARGIN.left - CHART_MARGIN.right;
    const plotHeight = height - CHART_MARGIN.top - CHART_MARGIN.bottom;
    const x = hz => CHART_MARGIN.left + (hz / nyquist) * plotWidth;
    const y = db => CHART_MARGIN.top + (Math.max(CHART_MIN_DB, Math.min(0, db)) / CHART_MIN_DB) * plotHeight;
    audioAnalysis.geometry = { plotWidth, nyquist, binHz, bins, x, y };

    // Recessive grid and axes.
    context.font = "11px system-ui, -apple-system, 'Segoe UI', sans-serif";
    context.fillStyle = color("--chart-text-secondary");
    context.lineWidth = 1;
    context.textAlign = "right";
    context.textBaseline = "middle";
    for (let db = 0; db >= CHART_MIN_DB; db -= 20) {
        const lineY = Math.round(y(db)) + 0.5;
        context.strokeStyle = db === CHART_MIN_DB ? color("--chart-axis") : color("--chart-grid");
        context.beginPath();
        context.moveTo(CHART_MARGIN.left, lineY);
        context.lineTo(width - CHART_MARGIN.right, lineY);
        context.stroke();
        context.fillText(`${db} dB`, CHART_MARGIN.left - 6, lineY);
    }
    const tickStep = plotWidth < 360 ? 1000 : 500;
    context.textAlign = "center";
    context.textBaseline = "top";
    context.strokeStyle = color("--chart-axis");
    for (let hz = 0; hz <= nyquist; hz += tickStep) {
        const tickX = Math.round(x(hz)) + 0.5;
        context.beginPath();
        context.moveTo(tickX, y(CHART_MIN_DB));
        context.lineTo(tickX, y(CHART_MIN_DB) + 4);
        context.stroke();
        context.fillText(hz === nyquist ? `${formatHz(hz)} Hz` : formatHz(hz), tickX, y(CHART_MIN_DB) + 7);
    }

    const available = FFT_SERIES.filter(series => seriesValues(data, series.key));
    if (available.length === 0) {
        context.textAlign = "center";
        context.textBaseline = "middle";
        context.fillText("Sin datos todavia: graba o haz un aplauso", CHART_MARGIN.left + plotWidth / 2,
            CHART_MARGIN.top + plotHeight / 2);
        return;
    }

    // Series lines (bin 0 is DC and is skipped).
    context.lineWidth = 2;
    context.lineJoin = "round";
    context.lineCap = "round";
    for (const series of available) {
        const values = seriesValues(data, series.key);
        context.strokeStyle = color(series.colorVar);
        context.setLineDash(series.dashed ? [5, 4] : []);
        context.beginPath();
        for (let bin = 1; bin < bins; bin++) {
            const pointX = x(bin * binHz);
            const pointY = y(values[bin]);
            if (bin === 1) context.moveTo(pointX, pointY);
            else context.lineTo(pointX, pointY);
        }
        context.stroke();
    }
    context.setLineDash([]);

    // Crosshair and markers at the hovered bin.
    const tooltip = document.getElementById("fftTooltip");
    if (audioAnalysis.hoverBin === null) {
        tooltip.hidden = true;
        return;
    }
    const hoverX = Math.round(x(audioAnalysis.hoverBin * binHz)) + 0.5;
    context.strokeStyle = color("--chart-text-secondary");
    context.lineWidth = 1;
    context.beginPath();
    context.moveTo(hoverX, CHART_MARGIN.top);
    context.lineTo(hoverX, y(CHART_MIN_DB));
    context.stroke();
    for (const series of available) {
        const pointY = y(seriesValues(data, series.key)[audioAnalysis.hoverBin]);
        context.beginPath();
        context.arc(hoverX, pointY, 4, 0, Math.PI * 2);
        context.fillStyle = color(series.colorVar);
        context.fill();
        context.lineWidth = 2;
        context.strokeStyle = color("--chart-surface");
        context.stroke();
    }
    renderFftTooltip(available, hoverX, width);
}

function renderFftTooltip(available, hoverX, width) {
    const tooltip = document.getElementById("fftTooltip");
    const { binHz } = audioAnalysis.geometry;
    const styles = getComputedStyle(tooltip.closest(".fft-chart"));
    tooltip.replaceChildren();

    const title = document.createElement("div");
    title.className = "tooltip-title";
    title.textContent = `${Math.round(audioAnalysis.hoverBin * binHz)} Hz`;
    tooltip.appendChild(title);
    for (const series of available) {
        const row = document.createElement("div");
        row.className = "tooltip-row";
        const key = document.createElement("span");
        key.className = series.dashed ? "line-key dashed" : "line-key";
        key.style.color = styles.getPropertyValue(series.colorVar).trim();
        const value = document.createElement("strong");
        value.textContent = `${seriesValues(audioAnalysis.data, series.key)[audioAnalysis.hoverBin]} dB`;
        const label = document.createElement("span");
        label.textContent = series.label;
        row.append(key, value, label);
        tooltip.appendChild(row);
    }

    tooltip.hidden = false;
    const tooltipWidth = tooltip.offsetWidth;
    const left = hoverX + 12 + tooltipWidth > width ? hoverX - 12 - tooltipWidth : hoverX + 12;
    tooltip.style.left = `${Math.max(0, left)}px`;
}

function setFftHoverBin(bin) {
    const geometry = audioAnalysis.geometry;
    if (bin !== null && geometry) {
        bin = Math.max(1, Math.min(geometry.bins - 1, bin));
    }
    if (bin === audioAnalysis.hoverBin) return;
    audioAnalysis.hoverBin = bin;
    drawFftChart();
}

function setupFftChartInteraction() {
    const canvas = document.getElementById("fftChart");
    canvas.addEventListener("pointermove", event => {
        const geometry = audioAnalysis.geometry;
        if (!geometry) return;
        const rect = canvas.getBoundingClientRect();
        const hz = (event.clientX - rect.left - CHART_MARGIN.left) / geometry.plotWidth * geometry.nyquist;
        setFftHoverBin(Math.round(hz / geometry.binHz));
    });
    canvas.addEventListener("pointerleave", () => setFftHoverBin(null));
    canvas.addEventListener("blur", () => setFftHoverBin(null));
    canvas.addEventListener("keydown", event => {
        const geometry = audioAnalysis.geometry;
        if (!geometry) return;
        const current = audioAnalysis.hoverBin ?? Math.floor(geometry.bins / 2);
        const step = event.shiftKey ? 8 : 1;
        if (event.key === "ArrowRight") setFftHoverBin(current + step);
        else if (event.key === "ArrowLeft") setFftHoverBin(current - step);
        else if (event.key === "Escape") setFftHoverBin(null);
        else return;
        event.preventDefault();
    });
    window.addEventListener("resize", drawFftChart);
}

async function onRecordClapClick() {
    const button = document.getElementById("recordClapButton");
    button.disabled = true;
    audioAnalysis.recording = true;
    setStatusOutput("clapRecordStatus", "Grabando: aplaude una vez cerca del microfono...");
    try {
        const response = await fetch("/recordClap", { method: "POST" });
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        const deadline = Date.now() + 9000;
        let data;
        do {
            await sleep(300);
            data = await fetchAudioAnalysis();
        } while (data.recordStatus === "recording" && Date.now() < deadline);

        audioAnalysis.recording = false;
        applyAudioAnalysis(data);
        if (data.recordStatus === "recorded") {
            setStatusOutput("clapRecordStatus",
                "✓ Aplauso grabado. Desde ahora solo los sonidos con un espectro parecido apagaran la lampara.");
        } else if (data.recordStatus === "timeout") {
            setStatusOutput("clapRecordStatus",
                "No se detecto ningun aplauso. Aplaude mas fuerte, sube la ganancia o baja el volumen de apagado.", true);
        } else {
            setStatusOutput("clapRecordStatus", "La grabacion se cancelo.", true);
        }
    } catch (error) {
        console.error("No se pudo grabar el aplauso:", error);
        setStatusOutput("clapRecordStatus", `Error al grabar el aplauso: ${error.message}`, true);
    } finally {
        audioAnalysis.recording = false;
        button.disabled = false;
    }
}

async function onClearClapClick() {
    if (!window.confirm("¿Borrar el aplauso grabado?")) return;
    try {
        const response = await fetch("/clapTemplate", { method: "DELETE" });
        if (!response.ok) {
            throw new Error(await response.text() || `HTTP ${response.status}`);
        }
        await pollAudioAnalysis(true);
    } catch (error) {
        console.error("No se pudo borrar el aplauso:", error);
        setStatusOutput("clapRecordStatus", `Error al borrar el aplauso: ${error.message}`, true);
    }
}

async function postAudioSettings(settings) {
    const response = await fetch("/audioSettings", {
        method: "POST",
        headers: { "Content-Type": "application/x-www-form-urlencoded" },
        body: new URLSearchParams(settings)
    });
    if (!response.ok) {
        throw new Error(await response.text() || `HTTP ${response.status}`);
    }
}

function onClapSimilarityInput(event) {
    document.getElementById("clapSimilarityValue").value = `${event.target.value}%`;
}

async function onClapSimilarityChange(event) {
    try {
        await postAudioSettings({ minimumSimilarity: event.target.value });
        await pollAudioAnalysis(true);
    } catch (error) {
        console.error("No se pudo guardar la similitud minima:", error);
        setStatusOutput("clapRecordStatus", `Error al guardar la similitud: ${error.message}`, true);
    }
}

function updateFilterInputs() {
    const type = document.getElementById("filterType").value;
    const isBand = BAND_FILTERS.includes(type);
    document.getElementById("filterFrequencyGroup").hidden = type === "none";
    document.getElementById("filterUpperGroup").hidden = !isBand;
    document.getElementById("filterFrequencyLabel").textContent =
        isBand ? "Frecuencia inferior (Hz):" : "Frecuencia de corte (Hz):";
}

function onFilterTypeChange() {
    updateFilterInputs();
}

async function onApplyFilterClick() {
    const type = document.getElementById("filterType").value;
    const frequency = Math.round(Number(document.getElementById("filterFrequency").value));
    const upper = Math.round(Number(document.getElementById("filterUpper").value));
    const inRange = value => Number.isFinite(value) && value >= 20 && value <= 3950;

    if (type !== "none" && !inRange(frequency)) {
        setStatusOutput("filterStatus", "La frecuencia debe estar entre 20 y 3950 Hz.", true);
        return;
    }
    if (BAND_FILTERS.includes(type) && (!inRange(upper) || upper < frequency + 50)) {
        setStatusOutput("filterStatus",
            "La frecuencia superior debe estar entre 20 y 3950 Hz y al menos 50 Hz por encima de la inferior.", true);
        return;
    }

    const settings = { filterType: type };
    if (type !== "none") settings.filterFrequency = frequency;
    if (BAND_FILTERS.includes(type)) settings.filterUpper = upper;
    const button = document.getElementById("applyFilterButton");
    button.disabled = true;
    try {
        await postAudioSettings(settings);
        await pollAudioAnalysis(true);
        const data = audioAnalysis.data;
        setStatusOutput("filterStatus", data && data.templateValid && !data.templateFilterMatches
            ? "✓ Filtro aplicado. Vuelve a grabar el aplauso con este filtro."
            : "✓ Filtro aplicado.");
    } catch (error) {
        console.error("No se pudo aplicar el filtro:", error);
        setStatusOutput("filterStatus", `Error al aplicar el filtro: ${error.message}`, true);
    } finally {
        button.disabled = false;
    }
}

async function resetWifiConfiguration() {
    if (!window.confirm("Se borrara la red Wi-Fi guardada y la lampara se reiniciara. ¿Continuar?")) {
        return;
    }
    const button = document.getElementById("resetWifiButton");
    button.disabled = true;
    try {
        const response = await fetch("/deleteWifiConfig", { method: "DELETE" });
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        setConnectionStatus("Wi-Fi borrado. La lampara se reiniciara; conectate a su portal de configuracion.");
    } catch (error) {
        console.error("No se pudo borrar la configuracion Wi-Fi:", error);
        setConnectionStatus(`Error al restablecer Wi-Fi: ${error.message}`, true);
        button.disabled = false;
    }
}


function onPulseButtonClick() {
    showPanelTab("pulse-tab", "Configura el ritmo del pulso");
    setActiveEffect(lampStatus.effect === "pulse" ? "static" : "pulse");
}

function onPulseInputChange(event) {
    const value = Math.max(10, Math.min(300, Number(event.target.value) || 60));
    event.target.value = value;
    lampStatus.pulseBpm = value;
    sendDataToEsp();
}

function onPulseSoftChange(event) {
    lampStatus.pulseSoft = event.target.checked;
    sendDataToEsp();
}

function onCandleButtonClick() {
    showPanelTab("candle-tab", "Configura el efecto vela y la temperatura de la luz");
    setActiveEffect(lampStatus.effect === "candle" ? "static" : "candle");
}

function onCandleFlickerChange(event) {
    lampStatus.candleFlicker = event.target.checked;
    sendDataToEsp();
}

function onColorTemperatureSwitchChange(event) {
    lampStatus.colorTemperatureEnabled = event.target.checked;
    document.getElementById("colorTemperatureSlider").disabled = !event.target.checked;
    if (event.target.checked) {
        onColorTemperatureChange({ target: document.getElementById("colorTemperatureSlider") });
    } else {
        sendDataToEsp();
    }
}

function onColorTemperatureChange(event) {
    lampStatus.colorTemperature = Number(event.target.value);
    const rgb = kelvin2rgb(lampStatus.colorTemperature);
    updateColorUI(rgbToHex(rgb[0], rgb[1], rgb[2]));
}

function onColorTemperatureInput(event) {
    const rgb = kelvin2rgb(Number(event.target.value));
    updateColorUI(rgbToHex(rgb[0], rgb[1], rgb[2]), false);
}

function readColorSequence() {
    return [...document.querySelectorAll(".color-container")].map(container => {
        const color = container.querySelector('input[type="color"]').value.toLowerCase();
        const durationInput = container.querySelector('input[type="number"]');
        const seconds = Math.max(1, Math.min(60, Number(durationInput.value) || 10));
        durationInput.value = seconds;
        return { color, seconds };
    });
}

function updateColorSequence() {
    const sequence = readColorSequence();
    if (sequence.length === 0 || sequence.length > 12) {
        setConnectionStatus("La secuencia debe tener entre 1 y 12 colores", true);
        return;
    }
    lampStatus.sequence = sequence;
    sendDataToEsp();
}

function onAddColorButtonClick(event) {
    event.preventDefault();
    const area = document.querySelector(".drag-area");
    if (area.children.length >= 12) {
        setConnectionStatus("La secuencia admite hasta 12 colores", true);
        return;
    }

    const container = document.createElement("div");
    container.className = "color-container";
    container.draggable = true;
    container.innerHTML = '<input type="color" class="colors-sequence-input" value="#ffffff" aria-label="Color de secuencia">'
        + '<input type="number" min="1" max="60" value="10" aria-label="Duracion en segundos">'
        + '<button type="button" class="remove-color" aria-label="Eliminar color">×</button>';
    area.appendChild(container);
    updateColorSequence();
}

async function syncDeviceStatus() {
    try {
        const response = await fetch("/lampStatus");
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        const status = await response.json();
        statusPollFailed = false;
        if (document.getElementById("connectionStatus").textContent === "Conectando...") {
            setConnectionStatus("Conectado");
        }
        if (typeof status.on === "boolean" && status.on !== lampStatus.on) {
            lampStatus.on = status.on;
            renderPowerState();
        }
    } catch (error) {
        if (!statusPollFailed) {
            console.error("No se pudo leer el estado de la lampara:", error);
            statusPollFailed = true;
        }
        if (document.getElementById("connectionStatus").textContent === "Conectando...") {
            setConnectionStatus("Sin respuesta del ESP32", true);
        }
    }
}

document.addEventListener("DOMContentLoaded", () => {
    const sequenceArea = document.querySelector(".drag-area");
    sequenceArea.addEventListener("change", updateColorSequence);
    sequenceArea.addEventListener("click", event => {
        if (!event.target.classList.contains("remove-color")) return;
        if (sequenceArea.children.length <= 1) {
            setConnectionStatus("La secuencia debe contener al menos un color", true);
            return;
        }
        event.target.closest(".color-container").remove();
        updateColorSequence();
    });
    sequenceArea.addEventListener("dragstart", event => {
        const item = event.target.closest(".color-container");
        if (!item) return;
        item.classList.add("dragging");
        event.dataTransfer.setData("text/plain", "");
    });
    sequenceArea.addEventListener("dragend", event => {
        event.target.closest(".color-container")?.classList.remove("dragging");
        updateColorSequence();
    });
    sequenceArea.addEventListener("dragover", event => {
        event.preventDefault();
        const dragging = sequenceArea.querySelector(".dragging");
        const target = event.target.closest(".color-container");
        if (dragging && target && target !== dragging) {
            const bounds = target.getBoundingClientRect();
            sequenceArea.insertBefore(dragging, event.clientX < bounds.left + bounds.width / 2 ? target : target.nextSibling);
        }
    });

    renderPowerState();
    updateColorUI("#ffffff", false);
    window.setInterval(syncDeviceStatus, 1000);

    buildFftLegend();
    setupFftChartInteraction();
    updateFilterInputs();
    pollAudioAnalysis(true);
    window.setInterval(pollAudioAnalysis, 800);
});
