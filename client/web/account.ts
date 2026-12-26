import { avatarTint, clearOrnament, colorControl, comboBox, displayNameFonts, loadCatalog, paintProfile, paintOrnament, styleSlider, svg } from "./settings.js";
import { mountAuth } from "./account/auth.js";
import { appearanceGrid } from "./account/appearance-grid.js";
import { AvatarCrop } from "./account/avatar-crop.js";
import { cropGestures } from "./account/crop-gestures.js";
import { accountSwitcher } from "./account/switcher.js";
import { accountConnections } from "./account/connections.js";
import { securitySettings } from "./account/security.js";
import type { Client, AccountAction, Account as AccountState } from "./driscord_web.js";

type Decoration = { id: string; name?: string; nameRu?: string; color?: string; accent?: string; style?: string; font?: string; shape?: string; rings?: number; marker?: boolean; asset?: { url: string; slice?: number; frames?: number; fps?: number } };
type DecorationCatalog = { avatarFrames?: Decoration[]; profileEffects?: Decoration[]; profileFrames?: Decoration[]; displayNameStyles?: Decoration[] };
type DecorationKey = "avatarFrame" | "profileEffect" | "profileFrame" | "displayNameStyle";

function decorationCatalog(): DecorationCatalog {
    return (window as Window & { driscordDecorations?: DecorationCatalog }).driscordDecorations ?? {};
}

const el = <T extends HTMLElement>(parent: ParentNode, selector: string) => parent.querySelector<T>(selector)!;

function field(label: string, type = "text", autocomplete: AutoFill = "off") {
    const wrapper = document.createElement("label");
    wrapper.className = "account-field";
    const caption = document.createElement("span");
    caption.textContent = label;
    const input = document.createElement("input");
    input.type = type;
    input.autocomplete = autocomplete;
    if (type === "email") input.inputMode = "email";
    wrapper.append(caption, input);
    return { wrapper, input };
}

function submitButton(label: string) {
    const button = document.createElement("button");
    button.className = "primary";
    button.type = "submit";
    button.textContent = label;
    return button;
}

function messageNode() {
    const node = document.createElement("p");
    node.className = "account-message";
    node.setAttribute("role", "status");
    node.hidden = true;
    return node;
}

function bannerControl(parent: HTMLElement, banner: HTMLImageElement, remove: HTMLButtonElement) {
    const root = document.createElement("section");
    root.className = "account-crop-control";
    const picker = document.createElement("input");
    picker.type = "file";
    picker.accept = "image/png,image/jpeg,image/webp,image/gif";
    picker.hidden = true;
    const choose = document.createElement("button");
    choose.type = "button";
    choose.className = "account-image-picker";
    choose.onclick = () => picker.click();
    const upload = submitButton("Сохранить");
    upload.type = "button";
    const cancel = document.createElement("button");
    cancel.textContent = "Отмена";
    cancel.type = "button";
    const status = messageNode();
    root.append(choose, picker, upload, cancel, remove, status);
    parent.append(root);
    let source = "", draft = "";
    function refresh() {
        choose.textContent = source ? "Заменить изображение баннера…" : "Выбрать изображение баннера…";
        remove.hidden = !source || !!draft;
        upload.hidden = cancel.hidden = !draft;
        banner.hidden = !source && !draft;
        if (draft || source) banner.src = draft || source;
        else banner.removeAttribute("src");
    }
    function clear() {
        if (draft) URL.revokeObjectURL(draft);
        draft = "";
        picker.value = "";
        status.hidden = true;
        refresh();
    }
    cancel.onclick = clear;
    picker.onchange = () => {
        const file = picker.files?.[0];
        if (!file) return;
        clear();
        if (file.size > 5 * 1024 * 1024 || !/^image\/(png|jpeg|webp|gif)$/.test(file.type)) {
            status.textContent = "Выберите PNG, JPEG, WebP или GIF размером до 5 МБ.";
            status.hidden = false;
            status.classList.add("error");
            return;
        }
        draft = URL.createObjectURL(file);
        upload.disabled = true;
        refresh();
    };
    banner.onload = () => { if (draft) upload.disabled = false; };
    banner.onerror = () => {
        if (!draft) return;
        clear();
        status.textContent = "Не удалось показать выбранный баннер.";
        status.hidden = false;
        status.classList.add("error");
    };
    refresh();
    return {
        root, status, actionStatus: status, upload, saved: clear,
        setSource(url: string) { source = url; refresh(); },
        async pngBase64() {
            if (!draft || !banner.naturalWidth) throw new Error("Сначала выберите изображение.");
            const canvas = document.createElement("canvas");
            canvas.width = 1200;
            canvas.height = 400;
            const context = canvas.getContext("2d");
            if (!context) throw new Error("Не удалось обработать изображение.");
            const width = Math.min(banner.naturalWidth, banner.naturalHeight * 3);
            context.drawImage(banner, (banner.naturalWidth - width) / 2, (banner.naturalHeight - width / 3) / 2,
                width, width / 3, 0, 0, canvas.width, canvas.height);
            return canvas.toDataURL("image/png").split(",")[1];
        },
    };
}

export function avatarControl(parent: HTMLElement, server = false) {
    const root = document.createElement("section");
    root.className = "account-crop-control";
    const picker = document.createElement("input");
    picker.type = "file";
    picker.accept = "image/png,image/jpeg,image/webp,image/gif";
    picker.hidden = true;
    const choose = document.createElement("button");
    choose.type = "button";
    choose.className = "account-image-picker";
    choose.textContent = "Выбрать изображение…";
    choose.onclick = () => picker.click();
    const status = messageNode();
    root.append(picker);
    root.hidden = true;
    parent.append(root);
    const cropDialog = dialog(server ? "Установить аватар сервера" : "Установить аватар", false);
    cropDialog.classList.toggle("server-avatar-crop", server);
    cropDialog.classList.add("account-editor", "account-crop-dialog");
    const header = cropDialog.querySelector("header")!;
    header.tabIndex = -1;
    header.autofocus = true;
    const body = document.createElement("section");
    const stage = document.createElement("div");
    stage.className = "account-crop-stage account-crop-avatar";
    stage.setAttribute("role", "img");
    stage.setAttribute("aria-label", "Предпросмотр аватара");
    const preview = new Image();
    preview.alt = "";
    preview.draggable = false;
    stage.append(preview);
    const zoomLabel = field("Масштаб", "range");
    zoomLabel.wrapper.className = "account-avatar-zoom";
    const slider = zoomLabel.input;
    slider.min = "0.1";
    slider.max = "8";
    slider.step = "any";
    const paintZoom = styleSlider(slider);
    const cropStatus = messageNode();
    const upload = document.createElement("button");
    upload.type = "button";
    upload.className = "account-crop-confirm";
    upload.textContent = "Сохранить";
    const cancel = document.createElement("button");
    cancel.type = "button";
    cancel.className = "account-crop-cancel";
    cancel.textContent = "Отмена";
    const actions = document.createElement("footer");
    actions.className = "account-crop-actions";
    actions.append(upload, cancel);
    body.append(choose, status, stage, zoomLabel.wrapper, cropStatus);
    cropDialog.append(body, actions);

    let crop: AvatarCrop | undefined;
    let objectUrl: string | undefined;
    const render = () => {
        slider.value = String(crop?.zoom ?? 1);
        paintZoom();
        if (!crop) return;
        const {x, y, width, height} = crop.rect;
        const percent = (n: number) => n * 100 / 320 + "%";
        Object.assign(preview.style, {
            left: percent(x), top: percent(y), width: percent(width), height: percent(height),
        });
    };
    const resetPointers = cropGestures(stage, () => crop, render);
    slider.oninput = () => {
        crop?.setZoom(slider.valueAsNumber);
        render();
    };
    function dispose() {
        resetPointers();
        crop = undefined;
        preview.removeAttribute("src");
        if (objectUrl) URL.revokeObjectURL(objectUrl);
        objectUrl = undefined;
        picker.value = "";
        status.hidden = cropStatus.hidden = true;
        slider.disabled = upload.disabled = true;
        render();
    }
    function fail(message: string) {
        dispose();
        status.textContent = message;
        status.classList.add("error");
        status.hidden = false;
    }
    preview.onload = () => {
        if (!preview.hasAttribute("src")) return;
        if (!preview.naturalWidth || !preview.naturalHeight) return fail("Не удалось прочитать изображение.");
        crop = new AvatarCrop(preview.naturalWidth, preview.naturalHeight);
        slider.min = "1";
        slider.max = "3";
        slider.disabled = upload.disabled = false;
        render();
    };
    preview.onerror = () => {
        if (preview.hasAttribute("src")) fail("Не удалось прочитать изображение.");
    };
    cancel.onclick = () => cropDialog.close();
    cropDialog.addEventListener("close", async () => {
        // Keep the crop visible through the dialog's exit transition.
        await Promise.allSettled(cropDialog.getAnimations().map(animation => animation.finished));
        if (!cropDialog.open) dispose();
    });
    cropDialog.onpointerdown = event => {
        if (event.target !== cropDialog) return;
        const r = cropDialog.getBoundingClientRect();
        if (event.clientX < r.left || event.clientX >= r.right || event.clientY < r.top || event.clientY >= r.bottom)
            cropDialog.close();
    };
    picker.onchange = () => {
        const selected = picker.files?.[0];
        if (!selected) return;
        if (selected.size > 5 * 1024 * 1024) return fail("Размер изображения не должен превышать 5 МБ.");
        if (!/^image\/(png|jpeg|webp|gif)$/.test(selected.type)) return fail("Выберите изображение PNG, JPEG, WebP или GIF.");
        dispose();
        objectUrl = URL.createObjectURL(selected);
        preview.src = objectUrl;
    };
    return {
        root,
        status,
        actionStatus: cropStatus,
        open(url?: string) {
            dispose();
            if (url) {
                const current = new URL(url, location.origin);
                if (current.origin === location.origin) preview.src = current.href;
            }
            cropDialog.showModal();
        },
        close() { cropDialog.close(); },
        destroy() { dispose(); cropDialog.remove(); root.remove(); },
        upload,
        async pngBase64() {
            if (!crop || !preview.complete) throw new Error("Сначала выберите изображение.");
            const {x, y, size} = crop.source;
            const canvas = document.createElement("canvas");
            const outputSize = server ? 256 : 512;
            canvas.width = canvas.height = outputSize;
            const context = canvas.getContext("2d");
            if (!context) throw new Error("Не удалось обработать изображение.");
            context.drawImage(preview, x, y, size, size, 0, 0, outputSize, outputSize);
            return canvas.toDataURL("image/png").slice("data:image/png;base64,".length);
        },
        saved() { cropDialog.close(); },
    };
}

function dialog(title: string, headerClose = true) {
    const root = document.createElement("dialog");
    root.className = "account-dialog";
    const header = document.createElement("header");
    const heading = document.createElement("h2");
    heading.textContent = title;
    const close = document.createElement("button");
    close.className = "account-close";
    close.type = "button";
    close.textContent = "Закрыть";
    close.onclick = () => root.close();
    header.append(heading);
    if (headerClose) header.append(close);
    root.append(header);
    document.body.append(root);
    return root;
}

function form(parent: HTMLElement) {
    const node = document.createElement("form");
    node.className = "account-form";
    parent.append(node);
    return node;
}

export function mountAccount(client: Client, error: (message: string) => void) {
    const api = client;
    const recoveryDialog = dialog("Сбросить пароль");
    const close = el<HTMLButtonElement>(recoveryDialog, ".account-close");
    close.setAttribute("aria-label", "Закрыть");
    close.replaceChildren(svg("close"));
    const switcher = accountSwitcher(api, error, mountAuth(api, recoveryDialog));

    const settingsButton = el<HTMLButtonElement>(document, "#settings");
    const settingsDialog = dialog("Учётная запись");
    const profileForm = form(settingsDialog);
    const avatar = document.createElement("img");
    avatar.className = "account-avatar-preview";
    avatar.alt = "Аватар аккаунта";
    avatar.hidden = true;
    profileForm.append(avatar);
    const display = field("Отображаемое имя");
    display.input.maxLength = api.accountLimits().name;
    let current: AccountState | undefined;
    const profileMessage = messageNode();
    const saveProfile = submitButton("Сохранить");
    const displayValue = document.createElement("span");
    const changeName = document.createElement("button");
    changeName.textContent = "Изменить";
    changeName.type = "button";
    const cancelName = document.createElement("button");
    cancelName.textContent = "Отмена";
    cancelName.type = "button";
    const editor = document.createElement("div");
    editor.className = "name-editor";
    display.input.placeholder = "Отображаемое имя";
    editor.append(display.input,saveProfile,cancelName);
    display.wrapper.append(displayValue,editor);
    const displayRow = document.createElement("div");
    displayRow.className = "account-value-row";
    displayRow.dataset.setting = "user.account.display-name";
    displayRow.dataset.searchTitle = display.wrapper.querySelector("span")?.textContent ?? "";
    displayRow.dataset.aliases = "аккаунт учётная запись отображаемое имя никнейм";
    displayRow.append(display.wrapper,changeName);
    const validateName = () => {
        saveProfile.disabled = !api.validName(display.input.value) || display.input.value.trim() === (current?.displayName || "");
    };
    display.input.oninput = validateName;
    function editName(active: boolean) {
        displayValue.hidden = changeName.hidden = active;
        editor.hidden = !active;
        display.input.value = current?.displayName || "";
        profileMessage.hidden = true;
        validateName();
        if (active) display.input.focus();
    }
    changeName.onclick = () => editName(true);
    cancelName.onclick = () => editName(false);
    const infoRow = (label: string) => {
        const row = document.createElement("div");
        row.className = "account-value-row";
        row.dataset.searchTitle = label;
        const group = document.createElement("div");
        const caption = document.createElement("span");
        const value = document.createElement("span");
        caption.textContent = label;
        group.append(caption,value);
        row.append(group);
        return { row, value };
    };
    const loginName = infoRow("Имя пользователя");
    loginName.row.dataset.aliases = "аккаунт учётная запись логин имя пользователя";
    const mail = infoRow("Электронная почта");
    mail.row.dataset.aliases = "аккаунт почта электронный адрес";
    const revealMail = document.createElement("button");
    revealMail.type = "button";
    const security = securitySettings(api, dialog, () => current?.email || "", email => {
        if (current) current.email = email;
        showMail(false);
    });
    revealMail.className = "email-reveal";
    const addressLine = document.createElement("span");
    addressLine.className = "account-mail";
    mail.value.replaceWith(addressLine);
    addressLine.append(mail.value, security.check);
    mail.row.append(revealMail);
    function showMail(visible: boolean) {
        const email = current?.email || "";
        revealMail.hidden = !email;
        revealMail.textContent = visible ? "Скрыть" : "Показать";
        mail.value.textContent = email ? (visible ? email : api.maskedEmail(email)) : "Адрес электронной почты не указан.";
        revealMail.onclick = () => showMail(!visible);
    }
    profileForm.append(displayRow, profileMessage, loginName.row, mail.row);
    loginName.row.dataset.setting = "user.account.username";
    mail.row.dataset.setting = "user.account.email";
    profileForm.classList.add("account-info");
    profileForm.onsubmit = event => {
        event.preventDefault();
        if (!editor.hidden && !saveProfile.disabled) api.updateProfile(display.input.value.trim(), (current?.visibility ?? "online") as Parameters<Client["updateProfile"]>[1]);
    };

    const appearance = document.createElement("div");
    appearance.className = "account-appearance";
    const accentRow = document.createElement("div");
    accentRow.className = "account-accent-row";
    const accent = colorControl("", "Цвет профиля");
    const accentHex = accent.input;
    accentHex.placeholder = "Акцент клиента";
    accentHex.classList.add("account-accent-hex");
    accentHex.ariaLabel = "Шестнадцатеричный цвет профиля";
    const accentStatus = messageNode();
    const saveAccent = document.createElement("button");
    saveAccent.type = "button";
    saveAccent.className = "account-accent-save";
    saveAccent.textContent = "Сохранить";
    // AppearanceAccentField.qml keeps a draft across unrelated account updates.
    let savedAccent = "";
    let savingAccent = false;
    const accentDraft = () => accentHex.value.trim().toUpperCase();
    function refreshAccent() {
        saveAccent.disabled = savingAccent || !accentHex.validity.valid || accentDraft() === savedAccent;
        accentHex.setAttribute("aria-invalid", String(!accentHex.validity.valid));
    }
    function resetAccent() {
        accent.value = savedAccent;
        accentStatus.hidden = true;
        refreshAccent();
    }
    accentHex.oninput = () => {
        accentStatus.hidden = true;
        refreshAccent();
    };
    saveAccent.onclick = () => {
        if (!saveAccent.disabled) api.setProfileAccent(accentDraft());
    };
    accentHex.onkeydown = event => {
        if (event.key !== "Enter" || event.isComposing) return;
        event.preventDefault();
        saveAccent.click();
    };
    refreshAccent();
    accentRow.append(accent, saveAccent);
    appearance.append(accentRow, accentStatus);

    const decorationButton = document.createElement("button");
    decorationButton.type = "button";
    decorationButton.className = "account-accent-save account-decoration-open";
    decorationButton.textContent = "Настроить профиль";
    decorationButton.dataset.setting = "user.profile-appearance.customize";
    decorationButton.dataset.searchTitle = decorationButton.textContent;
    decorationButton.dataset.aliases = "customize profile appearance avatar frame effect display name font профиль оформление аватар рамка эффект имя шрифт";
    const decorationDialog = document.createElement("dialog");
    decorationDialog.className = "account-dialog account-editor account-decoration-dialog";
    decorationDialog.setAttribute("aria-labelledby", "account-decoration-title");
    const decorationHeader = document.createElement("header");
    decorationHeader.tabIndex = -1;
    decorationHeader.autofocus = true;
    const decorationTitle = document.createElement("h2");
    decorationTitle.id = "account-decoration-title";
    decorationTitle.textContent = "Оформление профиля";
    decorationHeader.append(decorationTitle);
    const decorationTabs = document.createElement("nav");
    decorationTabs.className = "account-decoration-tabs";
    const decorationBody = document.createElement("div");
    decorationBody.className = "account-decoration-body";
    const decorationPreview = document.createElement("div");
    decorationPreview.className = "account-decoration-preview";
    const decorationBanner = document.createElement("div");
    decorationBanner.className = "account-decoration-cover";
    const decorationAvatar = document.createElement("div");
    decorationAvatar.className = "account-decoration-avatar";
    const decorationName = document.createElement("div");
    decorationName.className = "account-decoration-name";
    decorationPreview.append(decorationBanner, decorationAvatar, decorationName);
    const decorationOptions = document.createElement("div");
    decorationOptions.className = "account-decoration-options";
    decorationOptions.setAttribute("role", "radiogroup");
    function sizeOptions() {
        const width = decorationOptions.offsetWidth;
        if (!width) return;
        const {columns, gap, tileWidth, tileHeight} = appearanceGrid(width, decorationOptions.classList.contains("card-options"));
        decorationOptions.style.gridTemplateColumns = `repeat(${columns}, ${tileWidth}px)`;
        decorationOptions.style.columnGap = gap + "px";
        decorationOptions.style.gridAutoRows = tileHeight + 8 + "px";
    }
    new ResizeObserver(sizeOptions).observe(decorationOptions, {box:"border-box"});
    const choices = document.createElement("div");
    choices.className = "account-decoration-choices";
    const decorationNameControls = document.createElement("div");
    decorationNameControls.className = "account-decoration-name-controls";
    const decorationFont = comboBox("Шрифт", "", [], value => chooseDecoration("displayNameFont", value));
    const decorationColor = colorControl("", "Цвет имени", "", "var(--strong)");
    decorationColor.input.placeholder = "Цвет по умолчанию";
    decorationColor.previewTarget = decorationPreview;
    const fontCaption = document.createElement("span");
    fontCaption.textContent = "Шрифт";
    const colorCaption = document.createElement("span");
    colorCaption.textContent = "Цвет имени";
    decorationNameControls.append(fontCaption, decorationFont.element, colorCaption, decorationColor);
    choices.append(decorationOptions, decorationNameControls);
    const decorationFooter = document.createElement("footer");
    const decorationMessage = messageNode();
    const decorationCancel = document.createElement("button");
    decorationCancel.type = "button";
    decorationCancel.className = "account-close";
    decorationCancel.textContent = "Отмена";
    decorationCancel.onclick = () => decorationDialog.close();
    const decorationApply = document.createElement("button");
    decorationApply.type = "button";
    decorationApply.className = "account-accent-save";
    decorationApply.textContent = "Применить";
    decorationFooter.append(decorationMessage, decorationApply, decorationCancel);
    decorationBody.append(decorationPreview, choices);
    decorationDialog.append(decorationHeader, decorationTabs, decorationBody, decorationFooter);
    document.body.append(decorationDialog);
    const catalogStatus = document.createElement("p");
    catalogStatus.className = "account-decoration-status";
    catalogStatus.setAttribute("role", "status");
    const retryCatalog = document.createElement("button");
    retryCatalog.type = "button";
    retryCatalog.className = "neutral";
    retryCatalog.textContent = "Повторить";
    catalogStatus.tabIndex = -1;
    retryCatalog.onclick = () => {
        catalogStatus.focus({preventScroll: true});
        void loadCatalog();
    };
    appearance.append(decorationButton, catalogStatus, retryCatalog);

    const categories: { key: DecorationKey; label: string; catalog: keyof DecorationCatalog }[] = [
        { key: "avatarFrame", label: "Рамка аватара", catalog: "avatarFrames" },
        { key: "profileEffect", label: "Эффект профиля", catalog: "profileEffects" },
        { key: "profileFrame", label: "Рамка профиля", catalog: "profileFrames" },
        { key: "displayNameStyle", label: "Стиль имени", catalog: "displayNameStyles" },
    ];
    let decorationCategory: DecorationKey = "avatarFrame";
    let decorationEdits: Partial<Record<DecorationKey | "displayNameFont" | "displayNameColor", string>> = {};
    let decorationThumbnailObserver: IntersectionObserver | null = null;
    const decorationSaved = () => ({
        avatarFrame: current?.avatarFrame ?? "", profileEffect: current?.profileEffect ?? "",
        profileFrame: current?.profileFrame ?? "", displayNameStyle: current?.displayNameStyle ?? "",
        displayNameFont: current?.displayNameFont ?? "", displayNameColor: current?.displayNameColor ?? "",
    });
    const decorationDraft = () => Object.assign(decorationSaved(), decorationEdits);
    let savingDecorations = false;
    function updateDecorationActions() {
        const saved = decorationSaved();
        const changed = (Object.keys(decorationEdits) as (keyof typeof saved)[]).some(key => decorationEdits[key] !== saved[key]);
        decorationApply.disabled = savingDecorations || !changed || !decorationColor.input.validity.valid;
        decorationColor.disabled = savingDecorations;
        decorationFont.trigger.disabled = savingDecorations;
        for (const tile of decorationOptions.querySelectorAll("button")) tile.disabled = savingDecorations;
    }
    function chooseDecoration(key: keyof typeof decorationEdits, value: string) {
        if (savingDecorations || decorationDraft()[key] === value) return;
        if (decorationSaved()[key] === value) delete decorationEdits[key];
        else decorationEdits[key] = value;
        renderDecorationPreview();
    }
    function clearDecorationThumbnails() {
        decorationThumbnailObserver?.disconnect();
        decorationThumbnailObserver = null;
        decorationOptions.querySelectorAll<HTMLElement>(".decoration-miniature").forEach(clearOrnament);
    }
    decorationDialog.addEventListener("close", clearDecorationThumbnails);
    function renderDecorationPreview(rebuild = false) {
        const draft = decorationDraft();
        const catalog = decorationCatalog();
        const style = catalog.displayNameStyles?.find(item => item.id === draft.displayNameStyle);
        const label = current?.displayName || current?.name || "Отображаемое имя";
        function fillAvatar(target:HTMLElement) {
            target.textContent = [...label][0]?.toUpperCase() ?? "?";
            target.style.backgroundColor = avatarTint(label);
            const image = document.querySelector<HTMLImageElement>("#avatar img");
            if (image) target.replaceChildren(image.cloneNode(false));
        }
        fillAvatar(decorationAvatar);
        decorationName.textContent = label;
        decorationBanner.style.setProperty("--profile-accent", current?.profileAccent || "var(--brand)");
        const bannerImage = document.querySelector<HTMLImageElement>("#self-banner img");
        const currentBanner = decorationBanner.querySelector("img");
        if (bannerImage?.src !== currentBanner?.src) {
            currentBanner?.remove();
            if (bannerImage) decorationBanner.prepend(bannerImage.cloneNode(false));
        }
        paintOrnament(decorationPreview,decorationBanner,draft);
        paintProfile(decorationAvatar,decorationName,draft,{surface:"bgCard"});
        decorationNameControls.hidden = decorationCategory !== "displayNameStyle";
        [...decorationTabs.querySelectorAll<HTMLButtonElement>("button")].forEach((tab, index) => {
            tab.setAttribute("aria-pressed", String(categories[index].key === decorationCategory));
            tab.classList.toggle("selected", categories[index].key === decorationCategory);
        });
        decorationColor.fallbackColor = style?.color || getComputedStyle(document.documentElement).getPropertyValue("--strong").trim();
        if (!rebuild) {
            for (const tile of decorationOptions.querySelectorAll("button")) {
                const selected = tile.value === draft[decorationCategory];
                tile.classList.toggle("selected", selected);
                tile.setAttribute("aria-checked", String(selected));
                const sample = tile.querySelector("strong");
                if (sample) paintProfile(null, sample, {...draft, displayNameStyle: tile.value},
                    {appearancePreview:true, surface:selected ? "brand" : "neutral"});
            }
            updateDecorationActions();
            return;
        }
        clearDecorationThumbnails();
        decorationOptions.replaceChildren();
        decorationOptions.scrollTop = 0;
        choices.scrollTop = 0;
        const category = categories.find(item => item.key === decorationCategory)!;
        decorationOptions.setAttribute("aria-label", category.label);
        decorationOptions.classList.toggle("card-options", category.key === "profileEffect" || category.key === "profileFrame");
        sizeOptions();
        const entries = catalog[category.catalog] ?? [];
        const options: Decoration[] = [{ id: "", name: "None" }, ...entries];
        const thumbnails = new Map<HTMLElement, string>();
        for (const item of options) {
            const option = document.createElement("button");
            option.type = "button";
            option.className = "account-decoration-option";
            option.setAttribute("role", "radio");
            option.value = item.id;
            option.tabIndex = decorationOptions.childElementCount === 0 ? 0 : -1;
            option.setAttribute("aria-checked", String(draft[decorationCategory] === item.id));
            const title = document.documentElement.lang === "en" ? item.name || item.nameRu : item.nameRu || item.name;
            option.title = option.ariaLabel = item.id ? title || item.id : "Без оформления";
            option.classList.toggle("selected", draft[decorationCategory] === item.id);
            if (!item.id) {
                const caption = document.createElement("span");
                if (!decorationOptions.classList.contains("card-options")) caption.className = "decoration-none";
                caption.textContent = option.title;
                option.append(caption);
            }
            if (decorationCategory === "avatarFrame") {
                const miniature = document.createElement("span");
                miniature.className = "avatar";
                fillAvatar(miniature);
                paintProfile(miniature,miniature,{avatarFrame:item.id});
                option.prepend(miniature);
            } else if (decorationCategory === "displayNameStyle") {
                const name = document.createElement("strong");
                name.textContent = label;
                paintProfile(null,name,{...draft,displayNameStyle:item.id},
                    {appearancePreview:true, surface:item.id === draft.displayNameStyle ? "brand" : "neutral"});
                option.prepend(name);
            } else if (item.id) {
                const sample=document.createElement("span");
                const cover=document.createElement("span");
                sample.className="decoration-miniature";
                sample.append(cover);
                thumbnails.set(sample, item.id);
                option.replaceChildren(sample);
            }
            option.onclick = () => {
                for (const tile of decorationOptions.querySelectorAll("button")) tile.tabIndex = tile === option ? 0 : -1;
                chooseDecoration(decorationCategory, item.id);
            };
            decorationOptions.append(option);
        }
        if (thumbnails.size && typeof IntersectionObserver !== "undefined") {
            decorationThumbnailObserver = new IntersectionObserver(observations => {
                if (!decorationDialog.open || decorationCategory !== category.key) return;
                for (const observation of observations) {
                    const sample = observation.target as HTMLElement;
                    if (!sample.isConnected) continue;
                    if (observation.isIntersecting) {
                        const cover = sample.firstElementChild as HTMLElement;
                        paintOrnament(sample, cover, {[category.key]: thumbnails.get(sample)!});
                    } else {
                        clearOrnament(sample);
                    }
                }
            }, {root: decorationOptions});
            thumbnails.forEach((_id, sample) => decorationThumbnailObserver?.observe(sample));
        } else {
            thumbnails.forEach((id, sample) => {
                const cover = sample.firstElementChild as HTMLElement;
                paintOrnament(sample, cover, {[category.key]: id});
            });
        }
        updateDecorationActions();
        decorationFont.setOptions(displayNameFonts("Шрифт стиля"), draft.displayNameFont || "");
    }
    // A drag previews the name only. The inner Apply edits the draft, the outer Apply saves it.
    decorationColor.preview = color => {
        const draft = decorationDraft();
        paintProfile(null, decorationName, {...draft, displayNameColor: color ?? draft.displayNameColor}, {surface:"bgCard"});
    };
    decorationColor.input.oninput = () => {
        if (decorationColor.input.validity.valid) chooseDecoration("displayNameColor", decorationColor.value.toUpperCase());
        updateDecorationActions();
    };
    decorationOptions.onkeydown = event => {
        const tiles = [...decorationOptions.querySelectorAll("button")];
        const index = tiles.findIndex(tile => tile === event.target);
        if (index < 0) return;
        const columns = tiles.filter(tile => tile.offsetTop === tiles[0].offsetTop).length;
        const delta: Record<string, number> = {ArrowLeft:-1, ArrowRight:1, ArrowUp:-columns, ArrowDown:columns};
        if (!Object.hasOwn(delta, event.key)) return;
        event.preventDefault();
        const next = tiles[index + delta[event.key]];
        if (!next) return;
        tiles[index].tabIndex = -1;
        next.tabIndex = 0;
        next.focus({preventScroll:true});
        next.scrollIntoView({block:"nearest"});
    };
    for (const category of categories) {
        const tab = document.createElement("button");
        tab.type = "button";
        tab.className = "account-decoration-tab";
        tab.textContent = category.label;
        tab.onclick = () => { decorationCategory = category.key; renderDecorationPreview(true); };
        decorationTabs.append(tab);
    }
    function refreshDecorationTabs(loading = false) {
        // ProfileAppearanceSettingsPage.qml keeps the search destination visible even offline.
        const available = categories.some(category => decorationCatalog()[category.catalog]?.length);
        decorationButton.disabled = !available;
        catalogStatus.textContent = loading ? "Загрузка вариантов оформления…" : "Варианты оформления недоступны";
        retryCatalog.hidden = available || loading;
        if (!loading && document.activeElement === catalogStatus)
            (available ? decorationButton : retryCatalog).focus({preventScroll: true});
        catalogStatus.hidden = available;
    }
    decorationButton.onclick = () => {
        decorationEdits = {};
        decorationCategory = "avatarFrame";
        decorationMessage.hidden = true;
        decorationColor.value = decorationSaved().displayNameColor;
        renderDecorationPreview(true);
        decorationDialog.showModal();
        sizeOptions();
        choices.scrollTop = 0;
    };
    refreshDecorationTabs(true);
    window.addEventListener("driscord-catalog-loading", () => refreshDecorationTabs(true));
    window.addEventListener("driscord-catalog-error", () => refreshDecorationTabs());
    window.addEventListener("driscord-decorations", () => {
        refreshDecorationTabs();
        if (decorationDialog.open) renderDecorationPreview(true);
    });
    decorationApply.onclick = () => {
        if (decorationApply.disabled) return;
        const draft = decorationDraft();
        api.updateDecorations(draft.avatarFrame, draft.profileEffect, draft.profileFrame,
            draft.displayNameStyle, draft.displayNameFont, draft.displayNameColor);
    };
    profileForm.append(appearance);

    const avatarCrop = avatarControl(profileForm);
    const banner = document.createElement("img");
    banner.className = "account-banner-preview";
    banner.alt = "Обложка профиля";
    banner.hidden = true;
    profileForm.append(banner);
    const removeBanner = document.createElement("button");
    removeBanner.type = "button";
    removeBanner.className = "account-secondary";
    removeBanner.textContent = "Удалить обложку";
    removeBanner.hidden = true;
    removeBanner.onclick = () => api.removeProfileBanner();
    const bannerCrop = bannerControl(profileForm, banner, removeBanner);
    avatarCrop.upload.onclick = async () => {
        try {
            avatarCrop.upload.disabled = true;
            avatarCrop.actionStatus.hidden = true;
            api.uploadAvatar(await avatarCrop.pngBase64());
        } catch (failure) {
            avatarCrop.actionStatus.textContent = failure instanceof Error ? failure.message : "Не удалось подготовить изображение.";
            avatarCrop.actionStatus.hidden = false;
            avatarCrop.actionStatus.classList.add("error");
            avatarCrop.upload.disabled = false;
        }
    };
    bannerCrop.upload.onclick = async () => {
        try {
            bannerCrop.upload.disabled = true;
            bannerCrop.actionStatus.hidden = true;
            api.uploadProfileBanner(await bannerCrop.pngBase64());
        } catch (failure) {
            bannerCrop.actionStatus.textContent = failure instanceof Error ? failure.message : "Не удалось подготовить изображение.";
            bannerCrop.actionStatus.hidden = false;
            bannerCrop.actionStatus.classList.add("error");
            bannerCrop.upload.disabled = false;
        }
    };

    const detailsForm = form(settingsDialog);
    detailsForm.classList.add("profile-details");
    const pronouns = field("Местоимения");
    pronouns.input.maxLength = 40;
    const bio = document.createElement("label");
    bio.className = "account-field";
    const bioCaption = document.createElement("span");
    bioCaption.textContent = "О себе";
    const bioInput = document.createElement("textarea");
    bioInput.maxLength = 256;
    bioInput.rows = 4;
    bio.append(bioCaption, bioInput);
    const detailsMessage = messageNode();
    const saveDetails = submitButton("Сохранить");
    detailsForm.append(pronouns.wrapper, bio, detailsMessage, saveDetails);
    const validateDetails = () => {
        saveDetails.disabled = pronouns.input.disabled ||
            (pronouns.input.value.trim() === (current?.pronouns || "") && bioInput.value.trim() === (current?.bio || ""));
    };
    detailsForm.oninput = validateDetails;
    detailsForm.onsubmit = event => {
        event.preventDefault();
        if (!saveDetails.disabled) api.updateProfileDetails(pronouns.input.value.trim(), bioInput.value.trim());
    };

    const logout = document.createElement("button");
    logout.className = "account-logout";
    logout.type = "button";
    logout.textContent = "Выйти из аккаунта";
    logout.onclick = () => api.logout();
    settingsDialog.append(logout);
    settingsButton.onclick = () => settingsDialog.showModal();

    const targets = new Map<string, { message: HTMLElement; button: HTMLButtonElement }>([
        ["updateProfile", { message: profileMessage, button: saveProfile }],
        ["updateProfileDetails", { message: detailsMessage, button: saveDetails }],
        ["uploadAvatar", { message: avatarCrop.actionStatus, button: avatarCrop.upload }],
        ["setProfileAccent", { message: accentStatus, button: saveAccent }],
        ["updateDecorations", { message: decorationMessage, button: decorationApply }],
        ["uploadProfileBanner", { message: bannerCrop.actionStatus, button: bannerCrop.upload }],
        ["removeProfileBanner", { message: bannerCrop.status, button: removeBanner }],
    ]);
    window.addEventListener("driscord-account-action", event => {
        const result = (event as CustomEvent<AccountAction>).detail;
        const target = targets.get(result.action);
        if (!target) return;
        target.button.disabled = result.state === "pending";
        target.message.hidden = !result.message && result.state === "pending";
        target.message.textContent = result.message ?? "";
        target.message.classList.toggle("error", result.state === "error");
        if (result.action === "setProfileAccent") {
            savingAccent = result.state === "pending";
            refreshAccent();
        }
        if (result.state === "done" && result.action === "updateProfile") editName(false);
        if (result.action === "updateDecorations") {
            savingDecorations = result.state === "pending";
            updateDecorationActions();
        }
        if (result.action === "updateDecorations" && result.state === "done") {
            decorationEdits = {};
            renderDecorationPreview();
            decorationDialog.close();
        }
        if (result.state === "done" && result.action === "uploadAvatar") avatarCrop.saved();
        if (result.state === "done" && result.action === "uploadProfileBanner") bannerCrop.saved();
        if (result.action === "updateProfileDetails") {
            pronouns.input.disabled = bioInput.disabled = result.state === "pending";
            detailsMessage.hidden = result.state !== "error";
            validateDetails();
        }
    });
    window.addEventListener("driscord-account", event => {
        const account = (event as CustomEvent<AccountState>).detail;
        if (account.state === "ready") {
            current = account;
            if (decorationDialog.open) renderDecorationPreview();
            displayValue.textContent = account.displayName || "Вы ещё не указали отображаемое имя.";
            loginName.value.textContent = account.name;
            showMail(false);
            editName(false);
            security.refreshStatus();
            pronouns.input.value = account.pronouns ?? "";
            bioInput.value = account.bio ?? "";
            avatar.hidden = !account.avatarUrl;
            if (account.avatarUrl) avatar.src = new URL(account.avatarUrl, location.origin).href;
            bannerCrop.setSource(account.profileBannerUrl ? new URL(account.profileBannerUrl, location.origin).href : "");
            const nextAccent = (account.profileAccent || "").toUpperCase();
            if (accentDraft() === savedAccent || accentDraft() === nextAccent) accent.value = nextAccent;
            savedAccent = nextAccent;
            refreshAccent();
            validateDetails();
        } else if (account.state === "out") {
            current = undefined;
            savedAccent = "";
            savingAccent = false;
            resetAccent();
            security.reset();
            settingsDialog.close();
        }
    });
    settingsDialog.addEventListener("close", () => {
        showMail(false);
        editName(false);
        avatarCrop.close();
        bannerCrop.saved();
        security.close();
    });
    return {
        dialog: settingsDialog,
        profile: profileForm,
        avatar, banner, bannerControl: bannerCrop.root, appearance, accent, resetAccent,
        openAvatar: () => avatarCrop.open(current?.avatarUrl),
        clearBannerDraft: bannerCrop.saved,
        state: () => current,
        switcher,
        security,
        details: detailsForm,
        connections: accountConnections(client),
        logout,
    };
}
