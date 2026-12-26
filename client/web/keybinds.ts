type Binding = { code?: string; key?: string; modifiers: string[]; mouse?: number };
type Action = {
    id: string;
    label: string;
    defaults: Binding | null;
    run: () => void;
    available?: () => boolean;
};

const storageKey = "driscord-keybinds";
const modifierOrder = ["Control", "Alt", "Shift", "Meta"];
const english = document.documentElement.lang === "en";
const text = (en: string, ru: string) => english ? en : ru;
const labels = new Map<string, string>([
    ["Control", "Ctrl"], ["Alt", "Alt"], ["Shift", "Shift"], ["Meta", "Meta"],
    [" ", "Space"], ["ArrowUp", "↑"], ["ArrowDown", "↓"], ["ArrowLeft", "←"], ["ArrowRight", "→"],
    ["Escape", "Esc"], ["Backspace", "Backspace"], ["Delete", "Delete"], ["Enter", "Enter"],
    ["Tab", "Tab"], ["Home", "Home"], ["End", "End"], ["PageUp", "Page Up"], ["PageDown", "Page Down"],
]);

function readBindings():Record<string,Binding|null> {
    try {
        const value=JSON.parse(localStorage.getItem(storageKey)??"{}");
        if(value&&typeof value==="object"&&!Array.isArray(value)){
            const result:Record<string,Binding|null>={};
            for(const [id,binding] of Object.entries(value)){
                if(binding===null){result[id]=null;continue;}
                if(!binding||typeof binding!=="object")continue;
                const candidate=binding as Binding;
                if(!Array.isArray(candidate.modifiers)||!candidate.modifiers.every(item=>modifierOrder.includes(item)))continue;
                if(candidate.mouse!==undefined&&Number.isInteger(candidate.mouse)&&candidate.mouse>=1&&candidate.mouse<=5)
                    result[id]={mouse:candidate.mouse,modifiers:candidate.modifiers};
                else if(typeof candidate.code==="string"&&typeof candidate.key==="string")
                    result[id]={code:candidate.code,key:candidate.key,modifiers:candidate.modifiers};
            }
            return result;
        }
    } catch { /* Invalid or blocked storage leaves defaults in effect. */ }
    return {};
}

export function mountKeybinds(container:HTMLElement, toggleOverlay:()=>void) {
    const click=(selector:string)=>document.querySelector<HTMLButtonElement>(selector)?.click();
    const voiceStatus=()=>document.getElementById("voice-status") as HTMLElement|null;
    const voiceConnected=()=>voiceStatus()?.classList.contains("connected")===true;
    const serverActions=document.getElementById("servers");
    const moveServer=(direction:number)=>{
        const rows=[...(serverActions?.querySelectorAll<HTMLButtonElement>("button[data-id]")??[])];
        const current=rows.findIndex(button=>button.getAttribute("aria-current")==="true");
        if(rows.length>1&&current>=0)rows[(current+direction+rows.length)%rows.length].click();
    };
    const actions:Action[]=[
        {id:"toggleMute",label:text("Toggle mute","Включить или выключить микрофон"),defaults:{code:"KeyM",key:"M",modifiers:["Control","Shift"]},run:()=>click("#mic")},
        {id:"toggleDeafen",label:text("Toggle deafen","Включить или выключить звук собеседников"),defaults:null,run:()=>click("#deafen")},
        {id:"disconnect",label:text("Disconnect from voice","Отключиться от голосового канала"),defaults:null,run:()=>{if(!voiceStatus()?.hidden)click("#leave");}},
        {id:"previousServer",label:text("Previous server","Предыдущий сервер"),defaults:null,run:()=>moveServer(-1)},
        {id:"nextServer",label:text("Next server","Следующий сервер"),defaults:null,run:()=>moveServer(1)},
        {id:"createServer",label:text("Create a server","Создать сервер"),defaults:null,run:()=>click("#create-server")},
        {id:"openSettings",label:text("Open settings","Открыть настройки"),defaults:null,run:()=>click("#settings")},
        {id:"showKeybinds",label:text("Show keybinds","Показать сочетания клавиш"),defaults:{code:"Slash",key:"/",modifiers:["Control"]},run:()=>window.dispatchEvent(new CustomEvent("driscord-settings",{detail:"keys"}))},
        {id:"toggleOverlayEdit",label:text("Edit voice overlay","Изменить оверлей голоса"),
            defaults:{code:"KeyO",key:"O",modifiers:["Control","Shift"]},run:toggleOverlay,
            available:()=>!matchMedia("(pointer: coarse) and (hover: none)").matches},
        {id:"pushToTalk",label:text("Push to talk","Рация (говорить при удержании)"),defaults:null,run:()=>{}},
    ];
    const searchActionIds:Record<string,number>={
        toggleMute:0,toggleDeafen:1,disconnect:2,previousServer:3,nextServer:4,
        createServer:5,openSettings:6,showKeybinds:7,toggleOverlayEdit:8,pushToTalk:9,
    };
    const searchAliases=text("keyboard shortcut hotkey record clear reset binding",
        "клавиатурное сочетание горячая клавиша запись очистить сбросить назначение");
    const searchHint=text(
        "Click a shortcut to record it; use Remove or Reset to clear or restore it. Esc cancels recording.",
        "Нажмите сочетание, чтобы записать его; удалите или сбросьте, чтобы очистить или восстановить. Esc отменяет запись.");
    const stored=readBindings();
    const bindings:Record<string,Binding|null>={...stored};
    for(const action of actions)if(!Object.hasOwn(stored,action.id)&&action.defaults)bindings[action.id]=action.defaults;

    const root=document.createElement("div");root.className="keybinds-panel";
    const hint=document.createElement("p");hint.className="keybinds-help";
    hint.textContent=text(
        "Shortcuts work while the Driscord window is focused in this browser tab. Click a shortcut and press a key or mouse button; Esc cancels.",
        "Сочетания работают, когда окно Driscord в фокусе этой вкладки. Нажмите на сочетание, затем клавишу или кнопку мыши; Esc отменяет действие.");
    root.append(hint);
    const list=document.createElement("div");list.className="keybinds-list";
    root.append(list);
    const resetAll=document.createElement("button");resetAll.type="button";resetAll.className="keybinds-reset-all";
    resetAll.textContent=text("Reset all to defaults","Сбросить все настройки");
    root.append(resetAll);
    container.append(root);

    let recording:string|undefined;
    let heldCode:string|undefined;
    let heldMouse:number|undefined;
    let heldModifiers:string[]=[];
    let pttRestore=false;
    let pttReleasePending=false;
    const visibilityObserver=new MutationObserver(()=>{
        if(container.hidden)cancelRecording();
    });
    visibilityObserver.observe(container,{attributes:true,attributeFilter:["hidden"]});
    function save(){
        try{localStorage.setItem(storageKey,JSON.stringify(bindings));}catch{/* Keep the current bindings for this page session. */}
    }
    function keyLabel(key:string,code?:string){
        const arrows:Record<string,string>={ArrowUp:"↑",ArrowDown:"↓",ArrowLeft:"←",ArrowRight:"→"};
        if(arrows[key])return arrows[key];
        if(labels.has(key))return labels.get(key)!;
        if(key.length===1)return key.toLocaleUpperCase();
        if(code?.startsWith("Key"))return code.slice(3);
        if(code?.startsWith("Digit"))return code.slice(5);
        if(code?.startsWith("Numpad"))return code.slice(6);
        return key;
    }
    function ordered(modifiers:string[]){return modifierOrder.filter(item=>modifiers.includes(item));}
    function display(binding:Binding|null|undefined){
        if(!binding)return [];
        const parts=ordered(binding.modifiers).map(item=>labels.get(item)??item);
        if(binding.mouse!==undefined)parts.push(text(`Mouse ${binding.mouse}`,`Кнопка мыши ${binding.mouse}`));
        else parts.push(keyLabel(binding.key??"",binding.code));
        return parts;
    }
    function same(a:Binding|null|undefined,b:Binding|null|undefined){
        if(!a||!b)return false;
        if(a.mouse!==undefined||b.mouse!==undefined)return a.mouse===b.mouse&&ordered(a.modifiers).join("+")===ordered(b.modifiers).join("+");
        return a.code===b.code&&ordered(a.modifiers).join("+")===ordered(b.modifiers).join("+");
    }
    function assign(actionId:string,binding?:Binding){
        if(binding){
            for(const other of actions){
                if(other.id!==actionId&&bindings[other.id]&&same(bindings[other.id],binding)){
                    if(other.defaults)bindings[other.id]=null;
                    else delete bindings[other.id];
                }
            }
            bindings[actionId]=binding;
        }else if(actions.find(action=>action.id===actionId)?.defaults)bindings[actionId]=null;
        else delete bindings[actionId];
        recording=undefined;save();render();
    }
    function isDefault(action:Action){
        const binding=bindings[action.id];
        return action.defaults===null ? !binding : same(binding,action.defaults);
    }
    function render(){
        list.replaceChildren();
        for(const action of actions){
            const row=document.createElement("div");row.className="keybind-row";
            row.dataset.setting="user.keybinds/"+searchActionIds[action.id];
            row.dataset.searchTitle=action.label;
            row.dataset.aliases=searchAliases;
            row.dataset.searchHint=searchHint;
            const name=document.createElement("span");name.className="keybind-name";name.textContent=action.label;
            const recorder=document.createElement("button");recorder.type="button";recorder.className="keybind-recorder";
            recorder.setAttribute("aria-pressed",String(recording===action.id));
            recorder.replaceChildren();
            recorder.classList.remove("is-recording","is-unset");
            const values=recording===action.id?[]:display(bindings[action.id]);
            if(recording===action.id){
                recorder.textContent=text("Press key or button…","Нажмите клавишу или кнопку…");
                recorder.classList.add("is-recording");
            }else if(values.length){
                for(const value of values){
                    const cap=document.createElement("span");cap.className="keybind-cap";cap.textContent=value;recorder.append(cap);
                }
            }else{
                recorder.textContent=text("Not set","Не задано");
                recorder.classList.add("is-unset");
            }
            recorder.setAttribute("aria-label",`${text("Change the shortcut for","Изменить сочетание для")} ${action.label}`);
            recorder.disabled=action.available?.()===false;
            recorder.onclick=()=>{if(recording!==action.id){recording=action.id;render();}};
            recorder.addEventListener("pointerdown",event=>{
                if(recording!==action.id)return;
                event.preventDefault();event.stopPropagation();
                const button=event.button;
                if(button<0||button>4)return;
                assign(action.id,{mouse:button+1,modifiers:eventModifiers(event)});
            });
            const clear=document.createElement("button");clear.type="button";clear.className="keybind-clear";
            clear.textContent="×";clear.title=text("Remove the shortcut","Удалить сочетание");clear.setAttribute("aria-label",clear.title);clear.disabled=!bindings[action.id];
            clear.onclick=()=>assign(action.id,undefined);
            const reset=document.createElement("button");reset.type="button";reset.className="keybind-reset";
            reset.textContent=text("Reset","Сбросить");reset.title=text("Reset to default","Сбросить сочетание");reset.disabled=isDefault(action);
            reset.onclick=()=>assign(action.id,action.defaults??undefined);
            row.append(name,recorder,clear,reset);list.append(row);
        }
        const escapeRow=document.createElement("div");escapeRow.className="keybind-row keybind-escape-row";
        const escapeName=document.createElement("span");escapeName.className="keybind-name";
        escapeName.textContent=text("Close popups and dialogs, leave the enlarged view","Закрыть всплывающие окна и диалоги, выйти из увеличенного режима");
        const escapeCap=document.createElement("span");escapeCap.className="keybind-cap keybind-escape-cap";escapeCap.textContent="Esc";
        const escapeSlot=document.createElement("span");escapeSlot.className="keybind-escape-slot";escapeSlot.append(escapeCap);
        escapeRow.append(escapeName,escapeSlot);
        list.append(escapeRow);
    }
    function eventModifiers(event:KeyboardEvent|PointerEvent){
        return [event.ctrlKey?"Control":"",event.altKey?"Alt":"",event.shiftKey?"Shift":"",event.metaKey?"Meta":""].filter(Boolean);
    }
    function cancelRecording(){if(recording){recording=undefined;render();}}
    function isEditable(target:EventTarget|null){
        return target instanceof Element&&Boolean(target.closest("input,textarea,select,[contenteditable=true]"));
    }
    function dialogOpen(){return Boolean(document.querySelector("dialog[open]"));}
    function activityPickerOpen(){
        const dialogs=Array.from(document.querySelectorAll<HTMLDialogElement>("dialog[open]"));
        return dialogs.length===1&&dialogs[0].id==="activity-dialog";
    }
    function pressToTalk(){
        if(!voiceConnected())return;
        const mic=document.getElementById("mic") as HTMLButtonElement|null;
        const deafen=document.getElementById("deafen") as HTMLButtonElement|null;
        if(!mic||deafen?.ariaPressed==="true")return;
        pttRestore=mic.ariaPressed!=="true";
        pttReleasePending=false;
        if(pttRestore)mic.click();
    }
    function releaseToTalk(){
        if(!pttRestore)return;
        pttRestore=false;
        const mic=document.getElementById("mic") as HTMLButtonElement|null;
        if(!mic)return;
        if(mic.ariaPressed==="true")mic.click();
        else pttReleasePending=true;
    }
    const mic=document.getElementById("mic");
    if(mic)new MutationObserver(()=>{
        const button=mic as HTMLButtonElement;
        if(pttReleasePending&&button.ariaPressed==="true"){
            pttReleasePending=false;button.click();
        }
    }).observe(mic,{attributes:true,attributeFilter:["aria-pressed"]});

    function invoke(action:Action){
        if(action.available?.()===false)return;
        if(action.id==="pushToTalk")pressToTalk();
        else action.run();
    }
    function onKeyDown(event:KeyboardEvent){
        if(recording){
            event.preventDefault();event.stopImmediatePropagation();
            if(event.key==="Escape"){cancelRecording();return;}
            if(["Control","Alt","Shift","Meta"].includes(event.key))return;
            assign(recording,{code:event.code,key:event.key,modifiers:eventModifiers(event)});
            return;
        }
        if(event.repeat||event.isComposing)return;
        const modifiers=eventModifiers(event);
        const action=actions.find(candidate=>{
            const binding=bindings[candidate.id];
            return binding&&binding.mouse===undefined&&binding.code===event.code&&ordered(binding.modifiers).join("+")===ordered(modifiers).join("+");
        });
        if(!action||action.available?.()===false)return;
        const overlay = action.id==="toggleOverlayEdit";
        if(overlay && document.getElementById("app")?.hidden)return;
        if(isEditable(event.target)&&(!overlay||!event.ctrlKey&&!event.altKey&&!event.metaKey))return;
        if(dialogOpen()&&!overlay&&!(activityPickerOpen()&&(action.id==="toggleMute"||action.id==="toggleDeafen")))return;
        event.preventDefault();event.stopImmediatePropagation();
        if(action.id==="pushToTalk"){
            heldCode=event.code;heldModifiers=ordered(modifiers);invoke(action);
        }else invoke(action);
    }
    function onKeyUp(event:KeyboardEvent){
        if(heldCode===event.code||heldModifiers.includes(event.key)){
            heldCode=undefined;heldModifiers=[];releaseToTalk();
        }
    }
    function onPointerDown(event:PointerEvent){
        if(recording&&(!(event.target instanceof Element)||!event.target.closest(".keybind-recorder")))cancelRecording();
        if(recording||isEditable(event.target)||dialogOpen()||document.getElementById("app")?.hidden)return;
        if(event.target instanceof Element&&event.target.closest(".keybind-recorder"))return;
        const modifiers=eventModifiers(event);
        const action=actions.find(candidate=>{
            const binding=bindings[candidate.id];
            return binding?.mouse===event.button+1&&ordered(binding.modifiers).join("+")===ordered(modifiers).join("+");
        });
        if(!action||action.available?.()===false)return;
        event.preventDefault();event.stopImmediatePropagation();
        if(action.id==="pushToTalk"){
            heldMouse=event.button;heldModifiers=ordered(modifiers);invoke(action);
        }else invoke(action);
    }
    function onPointerUp(event:PointerEvent){
        if(heldMouse===event.button){heldMouse=undefined;heldModifiers=[];releaseToTalk();}
    }
    function onBlur(){heldCode=undefined;heldMouse=undefined;heldModifiers=[];releaseToTalk();cancelRecording();}
    function onVisibility(){if(document.hidden)onBlur();}
    const connection=voiceStatus();
    if(connection)new MutationObserver(()=>{if(!voiceConnected())onBlur();})
        .observe(connection,{attributes:true,attributeFilter:["class","hidden"]});
    document.getElementById("preferences")?.addEventListener("close",onBlur);

    document.addEventListener("keydown",onKeyDown,true);
    document.addEventListener("keyup",onKeyUp,true);
    document.addEventListener("pointerdown",onPointerDown,true);
    document.addEventListener("pointerup",onPointerUp,true);
    document.addEventListener("pointercancel",onBlur,true);
    window.addEventListener("blur",onBlur);
    document.addEventListener("visibilitychange",onVisibility);
    resetAll.onclick=()=>{
        for(const action of actions){
            delete bindings[action.id];
            if(action.defaults)bindings[action.id]=action.defaults;
        }
        cancelRecording();save();render();
    };
    render();
}
