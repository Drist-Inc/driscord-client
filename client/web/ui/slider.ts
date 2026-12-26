// DiscordSlider.qml. The native range keeps its keyboard and pointer behavior.
export function styleSlider(input:HTMLInputElement) {
    input.classList.add("discord-slider");
    const paint = () => {
        const min=Number(input.min || 0),max=Number(input.max || 100);
        const ratio=(input.valueAsNumber-min)/(max-min || 1);
        input.style.setProperty("--media-range-progress", ratio*100+"%");
    };
    input.addEventListener("input",paint);
    paint();
    return paint;
}
