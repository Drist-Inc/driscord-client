// ChannelPermissionEditor.qml keeps the previewed target separate from an explicit choice.
export type OverwriteTarget = {
    kind: "role" | "user";
    id: string;
    name: string;
    canEdit: boolean;
    allow: string[];
    deny: string[];
};
export type OverrideMode = "allow" | "deny" | "";

export const targetKey = (target: OverwriteTarget) => target.kind + ":" + target.id;

export class ChannelPermissions {
    targets: OverwriteTarget[] = [];
    active?: OverwriteTarget;
    explicit = false;
    private draft?: Pick<OverwriteTarget, "allow" | "deny">;
    private submitted = false;

    update(targets: OverwriteTarget[], pending: boolean, failed: boolean) {
        this.targets = targets;
        const previous = this.active;
        const target = previous && targets.find(item => targetKey(item) === targetKey(previous));
        this.active = target ?? targets[0];
        if (!target || !target.canEdit) {
            if (!target) this.explicit = false;
            this.draft = undefined;
            this.submitted = false;
        } else if (this.submitted && !pending) {
            if (!failed) this.draft = undefined;
            this.submitted = false;
        }
    }

    choose(key: string) {
        const target = this.targets.find(item => targetKey(item) === key);
        if (!target) return false;
        if (target !== this.active) {
            this.draft = undefined;
            this.submitted = false;
        }
        this.active = target;
        this.explicit = true;
        return true;
    }

    value(id: string): OverrideMode {
        const values = this.draft ?? this.active;
        return values?.allow.includes(id) ? "allow" : values?.deny.includes(id) ? "deny" : "";
    }

    set(id: string, value: OverrideMode) {
        if (!this.active?.canEdit || this.submitted) return;
        const values = this.draft ?? this.active;
        this.draft = {
            allow: values.allow.filter(key => key !== id),
            deny: values.deny.filter(key => key !== id),
        };
        if (value) this.draft[value].push(id);
    }

    submit(reset: boolean) {
        if (!this.active?.canEdit || this.submitted) return;
        this.submitted = true;
        const {allow, deny} = this.draft ?? this.active;
        return reset ? {allow: [], deny: []} : {allow, deny};
    }
}
