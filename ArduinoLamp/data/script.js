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
    bassReactive: false,
    clapTemplateReady: false,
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
    form.set("bassReactive", lampStatus.bassReactive ? "1" : "0");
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
    if (event.target.checked && !lampStatus.clapTemplateReady) {
        event.target.checked = false;
        setConnectionStatus("Primero graba una muestra de aplauso", true);
        return;
    }
    lampStatus.clapEnabled = event.target.checked;
    document.getElementById("clapVolumeSlider").disabled = !lampStatus.clapEnabled;
    sendDataToEsp();
}

function onBassReactiveChange(event) {
    lampStatus.bassReactive = event.target.checked;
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

async function trainClap() {
    const status = document.getElementById("clapTrainingStatus");
    const button = document.getElementById("trainClapButton");
    button.disabled = true;
    status.value = "Preparado: aplaude una vez ahora (tienes 8 segundos)";
    try {
        const response = await fetch("/trainClap", { method: "POST" });
        if (!response.ok) {
            throw new Error(`HTTP ${response.status}`);
        }
        await pollClapTrainingStatus();
    } catch (error) {
        console.error("No se pudo grabar la muestra de aplauso:", error);
        status.value = `Error: ${error.message}`;
        button.disabled = false;
    }
}

async function pollClapTrainingStatus() {
    const statusOutput = document.getElementById("clapTrainingStatus");
    const button = document.getElementById("trainClapButton");
    const response = await fetch("/clapTrainingStatus");
    if (!response.ok) {
        throw new Error(`HTTP ${response.status}`);
    }
    const result = await response.json();
    lampStatus.clapTemplateReady = result.ready === true;
    if (result.status === "waiting") {
        statusOutput.value = "Aplaude una vez ahora...";
        await new Promise(resolve => window.setTimeout(resolve, 300));
        return pollClapTrainingStatus();
    }
    if (result.status === "complete") {
        statusOutput.value = "Muestra de aplauso guardada.";
    } else if (result.status === "timeout") {
        statusOutput.value = "No se detecto el aplauso. Intentalo de nuevo.";
    } else if (result.status === "failed") {
        statusOutput.value = "No se pudo guardar la muestra en el dispositivo.";
    } else {
        throw new Error("La grabacion no se completo");
    }
    document.getElementById("clapSwitch").disabled = !lampStatus.clapTemplateReady;
    if (!lampStatus.clapTemplateReady) {
        lampStatus.clapEnabled = false;
        document.getElementById("clapSwitch").checked = false;
        document.getElementById("clapVolumeSlider").disabled = true;
        sendDataToEsp();
    }
    button.disabled = false;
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
        if (typeof status.bassReactive === "boolean" && status.bassReactive !== lampStatus.bassReactive) {
            lampStatus.bassReactive = status.bassReactive;
            document.getElementById("bassReactive").checked = status.bassReactive;
        }
        if (typeof status.clapTemplateReady === "boolean") {
            lampStatus.clapTemplateReady = status.clapTemplateReady;
            document.getElementById("clapSwitch").disabled = !status.clapTemplateReady;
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
});
