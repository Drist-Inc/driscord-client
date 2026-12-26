export type NavigationPreference = { kind:"home" } | { kind:"server"; serverId:string };

type Storage = {
    getItem(key:string):string|null;
    setItem(key:string,value:string|null):void;
};

function serverKey(user:string) { return "driscord-navigation-" + user; }
function channelKey(user:string,server:string) { return "driscord-navigation-" + user + "-" + server; }

export function readNavigationPreference(storage:Storage,user:string):NavigationPreference|undefined {
    const value = storage.getItem(serverKey(user));
    if (value === "home") return {kind:"home"};
    return value ? {kind:"server",serverId:value} : undefined;
}

export function saveServerPreference(storage:Storage,user:string,server:string) {
    storage.setItem(serverKey(user),server);
}

export function saveHomePreference(storage:Storage,user:string) {
    storage.setItem(serverKey(user),"home");
}

export function clearServerPreference(storage:Storage,user:string) {
    storage.setItem(serverKey(user),null);
}

export function readTextChannelPreference(storage:Storage,user:string,server:string) {
    return storage.getItem(channelKey(user,server)) ?? "";
}

export function saveTextChannelPreference(storage:Storage,user:string,server:string,channel:string) {
    storage.setItem(channelKey(user,server),channel);
}

export function clearTextChannelPreference(storage:Storage,user:string,server:string) {
    storage.setItem(channelKey(user,server),null);
}
