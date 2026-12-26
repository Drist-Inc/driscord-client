import type {SpaceAction,SpaceObjectInfo,SpaceSlot} from "../space.js";
import {comboBox} from "../settings.js";
import {toolSpin} from "./editor-controls.js";

const make=<K extends keyof HTMLElementTagNameMap>(tag:K,className="")=>{
    const element=document.createElement(tag);
    element.className=className;
    return element;
};

export function objectInspector(host:HTMLElement,action:SpaceAction,move:(id:number)=>void,
    iconButton:(name:string,label:string)=>HTMLButtonElement,texture:(url?:string)=>string,
    symbol:(name:string)=>SVGSVGElement, styleOptions:()=>{id:string;name:string}[] = () => []) {
    let supportId=0;
    let inspectedId=0;
    let openSlot=-1;
    let pendingSlot=-1;
    let lastAnchor:HTMLElement|undefined;
    let lastFocused:HTMLElement|undefined;
    const popupSerial=new WeakMap<HTMLElement,number>();
    const popupAnchors=new WeakMap<HTMLElement,HTMLElement>();
    const popupFocus=new WeakMap<HTMLElement,HTMLElement>();
    const popupHost=make("div","space-object-popups");
    const childPopup=make("section","space-object-popup space-object-child-popup");
    const gallery=make("section","space-object-popup space-object-gallery");
    childPopup.role=gallery.role="dialog";
    childPopup.tabIndex=gallery.tabIndex=-1;
    childPopup.setAttribute("aria-modal","false");
    gallery.setAttribute("aria-modal","true");
    childPopup.hidden=gallery.hidden=true;
    popupHost.append(childPopup,gallery);
    gallery.addEventListener("keydown",event=>{
        if(!["ArrowLeft","ArrowRight","ArrowUp","ArrowDown","Home","End"].includes(event.key)) return;
        if(!(event.target instanceof HTMLElement)||!event.target.matches(".space-object-choice")) return;
        const choices=[...gallery.querySelectorAll<HTMLButtonElement>(".space-object-choice")];
        const index=choices.indexOf(event.target as HTMLButtonElement);
        if(index<0) return;
        event.preventDefault();
        const next=event.key==="Home"?0:event.key==="End"?choices.length-1:
            Math.max(0,Math.min(choices.length-1,index+(event.key==="ArrowLeft"?-1:event.key==="ArrowRight"?1:event.key==="ArrowUp"?-2:2)));
        choices[next]?.focus();
    });
    host.append(popupHost);

    function image(source?:string,extra="") {
        const preview=make("span","space-object-preview "+extra);
        preview.setAttribute("aria-hidden","true");
        preview.style.backgroundImage=texture(source);
        return preview;
    }
    function safeFocus(node:HTMLElement|undefined) {
        if(node?.isConnected) node.focus({preventScroll:true});
    }
    function openPopup(popup:HTMLElement,anchor:HTMLElement,focusSelector:string) {
        lastAnchor=anchor;
        lastFocused=document.activeElement instanceof HTMLElement?document.activeElement:undefined;
        popup.hidden=false;
        position(popup,anchor);
        popupAnchors.set(popup,anchor);
        if(document.activeElement instanceof HTMLElement) popupFocus.set(popup,document.activeElement);
        const serial=(popupSerial.get(popup)??0)+1;popupSerial.set(popup,serial);
        requestAnimationFrame(()=>{
            if(popupSerial.get(popup)!==serial||popup.hidden) return;
            popup.dataset.open="true";
            safeFocus(popup.querySelector<HTMLElement>(focusSelector)??popup);
        });
    }
    function closePopup(popup:HTMLElement,restore=true) {
        if(popup.hidden) return;
        if(popup===gallery) {
            openSlot=-1;
            popupAnchors.get(gallery)?.removeAttribute("aria-expanded");
        } else inspectedId=0;
        const serial=(popupSerial.get(popup)??0)+1;popupSerial.set(popup,serial);
        delete popup.dataset.open;
        const finish=()=>{
            if(popupSerial.get(popup)!==serial||popup.dataset.open) return;
            popup.hidden=true;
            popup.style.height="";
            popupSerial.set(popup,serial+1);
            if(restore) safeFocus(popupAnchors.get(popup)??popupFocus.get(popup)??lastAnchor??lastFocused);
        };
        const transition=getComputedStyle(popup).transitionDuration.split(",")[0].trim();
        if(!transition||transition==="0s") finish();
        else {
            popup.addEventListener("transitionend",event=>{
                if(event.target===popup) finish();
            },{once:true});
            window.setTimeout(finish,350);
        }
    }
    function position(popup:HTMLElement,anchor:HTMLElement) {
        const hostBounds=host.getBoundingClientRect();
        const anchorBounds=anchor.getBoundingClientRect();
        const zoom=Number(document.documentElement.style.zoom)||1;
        const left=(anchorBounds.left-hostBounds.left)/zoom;
        const top=popup===childPopup ? (anchorBounds.bottom-hostBounds.top)/zoom-popup.offsetHeight :
            (anchorBounds.top-hostBounds.top)/zoom;
        popup.style.left=Math.max(12,Math.min(left-popup.offsetWidth-12,host.clientWidth-popup.offsetWidth-12))+"px";
        popup.style.top=Math.max(12,Math.min(top,host.clientHeight-popup.offsetHeight-12))+"px";
    }
    function outside(event:PointerEvent) {
        const target=event.target;
        if(!(target instanceof Node)) return;
        if(gallery.dataset.open && !gallery.contains(target)) closePopup(gallery);
        if(childPopup.dataset.open && !childPopup.contains(target)) closePopup(childPopup,false);
    }
    function reposition() {
        for(const popup of [childPopup,gallery]) {
            const anchor=popupAnchors.get(popup);
            if(!popup.hidden&&anchor?.isConnected) position(popup,anchor);
        }
    }
    function onKeydown(event:KeyboardEvent) {
        if(event.key!=="Escape" || (event.target as Element).closest('.media-select:has([aria-expanded="true"])')) return;
        if(!gallery.hidden) {event.preventDefault();event.stopPropagation();closePopup(gallery);}
        else if(!childPopup.hidden) {event.preventDefault();event.stopPropagation();closePopup(childPopup);}
    }
    document.addEventListener("pointerdown",outside,true);
    host.addEventListener("keydown",onKeydown,true);
    host.addEventListener("scroll",reposition,true);
    window.addEventListener("resize",reposition);

    function field(label:string,value:boolean,changed:(value:boolean)=>void) {
        const row=make("label","space-object-field space-option space-check");
        const caption=make("span");caption.textContent=label;
        const input=make("input");input.type="checkbox";input.checked=value;
        input.onchange=()=>changed(input.checked);
        row.append(caption,input,symbol("check"));
        return row;
    }
    function morph(popup:HTMLElement,update:()=>void) {
        const animate=!popup.hidden&&popup.dataset.open==="true";
        const before=animate?popup.offsetHeight:0;
        if(animate) popup.style.height="auto";
        update();
        if(!animate) return;
        const after=popup.offsetHeight;
        if(Math.abs(after-before)<1) {popup.style.height="";return;}
        popup.style.height=before+"px";
        requestAnimationFrame(()=>{
            if(popup.hidden||popup.dataset.open!=="true") return;
            popup.style.height=after+"px";
            popup.addEventListener("transitionend",event=>{
                if(event.target===popup) popup.style.height="";
            },{once:true});
            window.setTimeout(()=>{if(popup.dataset.open==="true") popup.style.height="";},350);
        });
    }
    function numberField(label:string,value:number,min:number,max:number,changed:(value:number)=>void) {
        const row=make("div","space-object-field");
        const caption=make("span");caption.textContent=label;
        row.append(caption,toolSpin(label,value,min,max,changed));
        return row;
    }
    function objectCard(target:HTMLElement,info:SpaceObjectInfo,child=false) {
        const focusKey=target.contains(document.activeElement)?(document.activeElement as HTMLElement).dataset.focusKey:undefined;
        target.replaceChildren();
        const header=make("div","space-object-card-heading");
        header.append(image(info.preview));
        const name=make("strong");name.textContent=info.name;
        const controls=make("div","space-object-card-tools");
        const moveButton=iconButton("move-object","Переместить объект");
        moveButton.classList.add("space-object-move");
        moveButton.hidden=!info.ground;
        moveButton.setAttribute("aria-pressed",String(tool==="moveObject"));
        moveButton.dataset.focusKey="move";
        moveButton.onclick=()=>move(info.id);
        const rotate=iconButton("rotate-right","Повернуть объект");
        rotate.disabled=(info.frames??0)<=1;rotate.dataset.focusKey="rotate";
        rotate.onclick=()=>action("space.edit.rotate",String(info.id));
        const mirror=iconButton("mirror-object","Отразить изображение");
        mirror.hidden=!info.mirrorable;mirror.setAttribute("aria-pressed",String(info.mirrored));mirror.dataset.focusKey="mirror";
        mirror.onclick=()=>action("space.edit.mirror",String(info.id),String(Number(!info.mirrored)));
        const remove=iconButton("trash","Удалить объект");remove.dataset.focusKey="delete";
        remove.onclick=()=>action("space.edit.removeObject",String(info.id));
        controls.append(moveButton,rotate,mirror,remove);
        header.append(name,controls);target.append(header);

        if(info.door) target.append(field("Дверь открыта",info.doorOpen??false,value=>action("space.edit.door",String(info.id),String(Number(value)))));
        if(info.wallMounted&&(info.wallMaxHeight??0)>(info.wallMinHeight??0))
            target.append(numberField("Высота размещения",info.wallHeight??0,info.wallMinHeight!,info.wallMaxHeight!,value=>action("space.edit.wallHeight",String(info.id),String(value))));
        if(info.ground) {
            target.append(field("Блокирует аватаров",info.blocksAvatars,value=>action("space.edit.blocks",String(info.id),String(Number(value)))));
            const hint=make("p","space-object-hint");hint.textContent="Отключите, чтобы участники могли занимать место под этим объектом. Для другой мебели по-прежнему нужно отдельное место.";target.append(hint);
        }
        const styles = styleOptions();
        if (styles.length) {
            const style = comboBox("Стиль отрисовки", info.style || "~", styles, value =>
                action("space.edit.objectStyle", String(info.id), value === "~" ? "" : value));
            const row = make("div", "space-object-field");
            row.append("Стиль отрисовки", style.element);
            target.append(row);
        }
        if(typeof info.drawPriority==="number") {
            const priority=comboBox("Порядок отрисовки",String(info.drawPriority),[
                {id:"-1",name:"Сзади"},{id:"0",name:"Авто"},{id:"1",name:"Спереди"}
            ],value=>action("space.edit.priority",String(info.id),value));
            const row=make("div","space-object-field");
            row.append("Порядок отрисовки",priority.element);
            target.append(row);
        }
        if(!child&&info.canDecorate&&info.slots?.length) renderSlots(target,info);
        if(info.monitor&&info.ground) {
            const width=comboBox("Ширина экрана",String(info.monitorWidth??2),[2,4,6,8].map(value=>({id:String(value),name:String(value)})),value=>
                action("space.edit.monitor",String(info.id),`${value},${Number(info.monitorDiagonal??false)}`));
            const row=make("div","space-object-field");
            row.append("Ширина экрана",width.element,"клеток");
            target.append(row);
            target.append(field("Диагональ сетки",info.monitorDiagonal??false,value=>
                action("space.edit.monitor",String(info.id),`${info.monitorWidth??2},${Number(value)}`)));
        }
        if(focusKey&&!target.hidden) safeFocus(target.querySelector<HTMLElement>(`[data-focus-key="${CSS.escape(focusKey)}"]`)??undefined);
    }
    function renderSlots(target:HTMLElement,info:SpaceObjectInfo) {
        const section=make("section","space-object-slots");
        const title=make("strong");title.textContent="Слоты расширения";section.append(title);
        const row=make("div","space-object-slot-row");section.append(row);
        for(const slot of info.slots) {
            const button=make("button","space-object-slot");button.type="button";
            const description=slot.objectId ? slot.itemName : "Пусто";
            button.setAttribute("aria-label",`${slot.name}: ${description}`);button.dataset.slot=String(slot.index);
            const preview=make("span","space-object-slot-preview");
            if(slot.objectId>0) preview.style.backgroundImage=texture(slot.preview);
            else preview.textContent="+";
            const slotName=make("span","space-object-slot-name");slotName.textContent=slot.name;
            const itemName=make("span","space-object-slot-item");itemName.textContent=description;
            button.append(preview,slotName,itemName);
            button.onclick=()=>{
                supportId=info.supportId;openSlot=slot.index;
                button.setAttribute("aria-expanded","true");
                fillGallery(slot);
                openPopup(gallery,button,".space-object-choice");
            };
            row.append(button);
        }
        target.append(section);
    }
    function fillGallery(slot:SpaceSlot) {
        const focusKey=gallery.contains(document.activeElement)?(document.activeElement as HTMLElement).dataset.focusKey:undefined;
        gallery.replaceChildren();
        const heading=make("strong","space-object-popup-title");heading.textContent=slot.name;gallery.append(heading);
        const choices=make("div","space-object-choice-grid");choices.setAttribute("role","listbox");
        for(const item of slot.choices) {
            const option=make("button","space-object-choice");option.type="button";option.setAttribute("role","option");
            option.setAttribute("aria-selected",String(slot.asset===item.asset));option.title=option.ariaLabel=item.name;
            option.dataset.focusKey="choice-"+item.asset;
            option.append(image(item.preview));
            const label=make("span");label.textContent=item.name;option.append(label);
            option.onclick=()=>{
                pendingSlot=slot.index;
                action("space.edit.decoration","",`${slot.index},${item.asset}`);
                closePopup(gallery,false);
            };
            choices.append(option);
        }
        gallery.append(choices);
        if(slot.objectId>0) {
            const edit=make("button","space-object-popup-action");edit.type="button";edit.textContent="Изменить предмет";
            edit.onclick=()=>{inspectedId=slot.objectId;closePopup(gallery,false);renderInspected();};gallery.append(edit);
            const clear=make("button","space-object-popup-action");clear.type="button";clear.textContent="Очистить слот";
            clear.onclick=()=>{action("space.edit.decoration","",`${slot.index},-1`);pendingSlot=-1;closePopup(gallery);};gallery.append(clear);
        }
        if(focusKey) safeFocus(gallery.querySelector<HTMLElement>(`[data-focus-key="${CSS.escape(focusKey)}"]`)??undefined);
    }
    function childInfo(info:SpaceObjectInfo) {
        const id=inspectedId;
        if(!id) return undefined;
        return info.slots.find(slot=>slot.objectId===id)?.item;
    }
    let currentInfo:SpaceObjectInfo|undefined;
    let tool="";
    function renderInspected() {
        if(!currentInfo) return;
        const item=childInfo(currentInfo);
        if(!item||item.id===currentInfo.id) {closePopup(childPopup,false);inspectedId=0;return;}
        inspectedId=item.id;
        morph(childPopup,()=>objectCard(childPopup,item,true));
        const card=currentInfoNode??host;
        if(childPopup.hidden || !childPopup.dataset.open) openPopup(childPopup,card,".space-object-card-tools button:not([hidden]):enabled");
        else {
            popupAnchors.set(childPopup,card);
            position(childPopup,card);
        }
    }
    let currentInfoNode:HTMLElement|undefined;
    function render(target:HTMLElement,selected:SpaceObjectInfo|null,nextTool:string) {
        tool=nextTool;
        const previous=currentInfo;
        currentInfo=selected??undefined;
        if(!selected) {
            close();return;
        }
        const focusKey=target.contains(document.activeElement)?(document.activeElement as HTMLElement).dataset.focusKey:undefined;
        currentInfoNode=make("div","space-object-card");
        objectCard(currentInfoNode,selected);
        target.append(currentInfoNode);
        if(focusKey) safeFocus(target.querySelector<HTMLElement>(`[data-focus-key="${CSS.escape(focusKey)}"]`)??undefined);
        if(supportId&&supportId!==selected.supportId) {
            inspectedId=0;closePopup(childPopup,false);closePopup(gallery,false);
        }
        supportId=selected.supportId;
        if(pendingSlot>=0) {
            const slot=selected.slots.find(value=>value.index===pendingSlot);
            if(slot?.item) {inspectedId=slot.item.id;pendingSlot=-1;}
        }
        if(selected.inspectedId && selected.inspectedId!==previous?.inspectedId) inspectedId=selected.inspectedId;
        if(openSlot>=0) {
            const slot=selected.slots.find(value=>value.index===openSlot);
            if(slot&& !gallery.hidden) {
                fillGallery(slot);
                const anchor=target.querySelector<HTMLElement>(`.space-object-slot[data-slot="${openSlot}"]`);
                if(anchor) {
                    anchor.setAttribute("aria-expanded","true");
                    popupAnchors.set(gallery,anchor);
                    position(gallery,anchor);
                }
            }
            else if(!slot) closePopup(gallery,false);
        }
        renderInspected();
    }
    function close() {
        pendingSlot=-1;openSlot=-1;inspectedId=0;supportId=0;currentInfo=undefined;currentInfoNode=undefined;
        closePopup(gallery,false);closePopup(childPopup,false);
    }
    return {render,close};
}
