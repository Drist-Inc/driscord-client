export type PrivateCall = {id:string; name:string; incoming:boolean; pending:boolean; expires:string};
export type PrivateCallState = {pending:boolean; ringing:boolean} &
    ({id?:undefined} | {id:string; conversation:string; title:string; outgoingUntil:string; peers:string[]});
type ChatPreview = {
    author?:string; own?:boolean; unknownAuthor?:boolean; preview?:string; timestamp?:string;
    lastMessageId?:string; unread?:boolean; hasAttachments?:boolean;
    notice?:"call"|"gif"|"join"|"leave"|"kick"|"other";
};
export type MobileFeed = {servers:Record<string,ChatPreview>;channels:Record<string,ChatPreview>};
export type Conversation = ChatPreview & {
    members?: (UserSummary & Omit<Member, "online">)[];
    groupName?:string; groupSaving?:boolean;
    id:string;name:string;unread:boolean;blocked:boolean;savedMessages?:boolean;
    username?:string; muted?:boolean; tag?:string; tagColor?:string;tagIcon?:string;
    avatar?:string;status?:Member["status"];
    avatarFrame?:string;profileEffect?:string;profileFrame?:string;
    displayNameStyle?:string;displayNameFont?:string;displayNameColor?:string;color?:string;
};
export type ActivityApp = { id:string;name:string;icon:string;category?:string;running:boolean;participants:number };
export type ActivityPopup = {
    server:string;channel:string;user:string;activity:string;durationMs:number;
    marks:{label:string;color:string;sides:number;dimmed:boolean}[];
};
export type ActivitySession = {
    compact?: boolean;
    id:string;appId:string;name:string;icon:string;server:string;channel:string;participants:number;participantIds:string[];mine:boolean;current?:boolean;
    previewTitle?:string;previewSubtitle?:string;previewVideo?:boolean;publishers?:string[];
};
export type ActivityLaunch = {
    id:string;appId:string;origin:string;url:string;title:string;generation:number;audioAvailable:boolean;
};
export type ActivityState = {
    phase:string;server:string;channel:string;call:number;voiceReady:boolean;apps:ActivityApp[];
    sessions:ActivitySession[];launch:ActivityLaunch|null;background?:ActivityLaunch[];error?:string;
};
export type SpaceRosterRoom = {id:number;name:string;floor:number;count:number;previews:string[]};
export type SpaceRosterChannel = {channel:string;rooms:SpaceRosterRoom[];otherCount:number};
export type SpaceRosters = {server:string;channels:SpaceRosterChannel[]};
export type Upload = {id:string;name:string;size:number;ready:boolean;failed:boolean;progress:number};
export type MemberRoles = {
    user:string; server:string;
    roles: {id:string; name:string; position:number; color:string; assigned:boolean; editable:boolean}[];
};
type InviteProblem = "invalid"|"expired"|"exhausted"|"unavailable";
type InviteDetails = Decorations & {
    name?:string; description?:string; greeting?:string; cover?:string; accent?:string;
    avatar?:string; online?:number; members?:number;
};
export type InvitePreview = InviteDetails & { loading:boolean; problem?:InviteProblem };
export type InviteCardUpdate = InviteDetails & { code:string; state:"loading"|"ready"|InviteProblem };
export type SavedGif = {id:string;attachmentId?:string;kind:"gif"|"animation";size:number;width?:number;height?:number};
export type GifUploadUpdate = {
    state:"idle"|"uploading"|"failed"|"tooLarge"|"quota"|"full"|"unsupported";
    progress:number; maxMiB:number;
};
export type SavedGifsUpdate = {items:SavedGif[];loaded:boolean};
export type GifFileUpdate = {id:string;preview:boolean;progress:number;ready:boolean};
export type LinkedMedia = {url:string;kind:"movie"|"picture";width:number;height:number;still:string};
export type ChannelLink = {
    serverId:string;channelId:string;roomId:number;floor:number;
};
export type ChannelCardUpdate = Pick<ChannelLink,"serverId"|"channelId"> & {
    avatar:string;faces:{name:string;avatar:string}[];count:number;
    serverName:string;channelName:string;kind:"text"|"voice"|"space"|"";
};
export type InviteUsers = {server:string;searched:boolean; users:(UserSummary & {inviteSent:boolean; invitePending:boolean})[]};
export type VoiceRegionsUpdate = {regions:string[];regionsLoading:boolean;regionsAvailable:boolean};
export type ChannelDeletionUpdate = {channelDeleting:boolean;channelDeleteError:string};
export type PublicServers = {
    busy:boolean; problem:""|"unavailable"|"limit"|"search"|"join";
    servers: (Server & {description:string; username:string; members:number})[];
};
export type IncomingMessage = Message & {
    server?:string; target?:string; notificationType:"channel"|"group"|"direct";
    notificationTitle?:string; notificationText?:string; notificationPreview?:"gif"|"attachment"; mentioned:boolean;
};
export type ExtraUpdate =
    | ["downloadProgress",{id:string;progress:number}]
    | ["memberRoles", MemberRoles]
    | ["link", {host:string;url:string}]
    | ["forwardResult" | "pokeResult", boolean]
    | ["poked", {id:string;name:string;message:string;avatar?:string}]
    | ["unreadServers", string[]]
    | ["regions", VoiceRegionsUpdate]
    | ["channelDeletion", ChannelDeletionUpdate]
    | ["channelDeleted", string]
    | ["gifs", SavedGifsUpdate]
    | ["gifFile", GifFileUpdate]
    | ["gifUpload", GifUploadUpdate]
    | ["sounds", {sounds:Server[]; busy:boolean}]
    | ["soundError", string]
    | ["soundClip", {pcm: string; sender?: string; durationMs?: number} | null]
    | ["activity", ActivityState]
    | ["activityPopup", ActivityPopup]
    | ["spaceRosters", SpaceRosters]
    | ["spaceMonitors",{channel:string; assignments:import("./space.js").MonitorSource[]}]
    | ["spacePresence",{server:string;channel:string;members:{id:string;room:number;camera:boolean;screen:boolean}[]}]
    | ["spaceRoomGrid", {channel:string;outline:string;cells:number[];edges:number[]}]
    | ["space" | "admin" | "overwrites" | "rolesChanged", unknown]
    | ["directs", Conversation[]]
    | ["groupHistory", {clearing:boolean;failed:boolean;message?:string}]
    | ["unread" | "typists", string[]]
    | ["openGroup" | "closeGroup" | "jumped",string]
    | ["invitePreview", InvitePreview]
    | ["inviteCards", InviteCardUpdate[]]
    | ["channelCards", ChannelCardUpdate[]]
    | ["incoming", IncomingMessage]
    | ["incomingCalls", PrivateCall[]]
    | ["foundUsers",UserSummary[]]
    | ["inviteUsers",InviteUsers]
    | ["composer",{channel:string;target?:Message;quote?:string;editing?:boolean;maxUploads:number;uploads:Upload[]}]
    | ["discovery",Discovery]
    | ["invites",{server:string;created:string;ownServerTime:string;allServerTime:string;allRecords:Record<string,unknown>[];ownRecords:Record<string,unknown>[];memberCount:number;template:Record<string,unknown>;templateLoading:boolean;templateError:string;inviteError:string;busy:boolean}]
    | ["publicServers", PublicServers];
export type Attachment = {id:string;name:string;size:number;width?:number;height?:number;title?:string;artist?:string;autoPlayLimit?:number;kind:"file"|"image"|"video"|"audio"};
export type AccountAction = {action:string;state:"pending"|"done"|"error";message?:string;value?:string;retryAfter?:number;formError?:boolean};
type Profile = Decorations & {avatar?:string;tag?:string;tagServerName?:string;tagColor?:string;tagIcon?:string;color?:string};
export type Server = ChatPreview & { id: string; name: string; avatar?:string };
export type ServerPreview = {
    server:string;
    channels:{name:string; count:number; space?:boolean; people:{name:string; avatar?:string; screen?:boolean}[]}[];
};
export type UserSummary = { id: string; name: string; username?: string; avatar?: string };
export type ReactionPerson = UserSummary & { emojis:string[] };
export type Channel = Server & {
    accent?:string;
    kind: "text" | "voice" | "space"; manage?:boolean; moderate?:boolean; attach?:boolean; connect?:boolean; write?:boolean; speak?:boolean;
    mediaLimits?: {canVideo:boolean; canStream:boolean; maxHeight:number; maxFps:number};
};
export type Writing = {
    channel:string;
    access:"pending"|"readOnly"|"blocked"|"ready";
    sending:boolean;
    cooling:boolean;
};
export type VoiceMember = Member & { camera:boolean; screen:boolean; muted:boolean; deafened:boolean };
export type VoiceRoom = { id:string; elapsed:number; members:VoiceMember[] };
export type Discovery = {channel:string;results:Message[];pins:Message[];searching:boolean;loadingPins:boolean;
    searchFailed:boolean;pinsFailed:boolean;moreResults:boolean;morePins:boolean};
export type MessageExcerpt = {
    id:string; author:string; authorId:string; text:string; avatar?:string;
    attachment?:"image"|"gif"|"video"|"animation"|"audio"|"file"|"unknown";
    system?:"join"|"leave"|"kick"|"call"; groupEvent?:boolean; actor?:string; actorId?:string;
    duration?:number; missed?:boolean;
};
export type Reply = {id:string; authorId?:undefined} | (MessageExcerpt & {quoted?:boolean; still?:string});
export type Message = Profile & MessageExcerpt & {
    source?:string; plain?:string; special?:boolean; replies?:number; threadUnread?:boolean; firstUnread?:boolean;
    read?:boolean; time:number; own:boolean; edited:boolean; pinned:boolean; reply?:Reply; forward?:string;
    files:Attachment[]; linked?:LinkedMedia; channelLink?:ChannelLink; inviteCode?:string;
    reactions:{emoji:string; count:number; mine:boolean}[];
};
export type Member = Profile & {
    id: string; name: string; online: boolean; kick?: boolean; username?: string;
    status?: "online" | "dnd" | "offline" | "unknown" | "invisible"; banner?: string; accent?: string; about?: string; pronouns?: string;
    owner?: boolean; blocked?: boolean; roleColor?:string; roleLabel?:string; sectionRole?:string; sectionPosition?:number;
};
export type Decorations = {avatarFrame?: string; profileEffect?: string; profileFrame?: string; displayNameStyle?: string; displayNameFont?: string; displayNameColor?: string};
export type Account = Decorations & { state: "out" | "pending" | "ready" | "error"; name: string; id: string; displayName?: string; pronouns?:string;bio?:string;email?:string; visibility?: string; avatarUrl?:string;profileBannerUrl?:string;profileAccent?:string; formError?: boolean; error?: string };
export type Voice = { state: "off" | "joining" | "connected" | "reconnecting"; channel: string };
export type AccountSettings = {
    tags: {id:string; name:string}[];
    selected?: {id:string; text:string; icon:string; color:string; server:string};
    saving: boolean;
    blocked: {id:string; name?:string; username?:string; avatar?:string}[];
};
export type TelegramAccount = {username:string; linkedAt:string};
export type Update = ExtraUpdate
    | ["accountSettings", AccountSettings]
    | ["telegram", TelegramAccount | null]
    | ["accountAction", AccountAction]
    | ["account", Account]
    | ["servers", Server[]]
    | ["mobileFeed", MobileFeed]
    | ["channels", { server: string; joined?:boolean; inviteVoice?:string; accent?:string; manage:boolean; owner:boolean;create:boolean;roles:boolean;mentionRoles?:{id:string;username:string;color:string}[];invite:boolean;viewInvites:boolean;manageInvites:boolean; channels: Channel[] }]
    | ["members", { server: string; members: Member[]; loading:boolean }]
    | ["presence", { server:string; channels: VoiceRoom[] }]
    | ["serverPreview", ServerPreview]
    | ["streamPreview", {request:string; peer:string; token:string}]
    | ["serverActivity", Record<string,"stream"|"voice"|"space">]
    | ["messages", { channel: string; writing:Writing; messages: Message[]; thread:boolean; root?:Message; peer?:Conversation; unreadThreads:boolean; context:boolean; more: boolean; loading: boolean; failed: boolean }]
    | ["sent", string]
    | ["writing", Writing]
    | ["refused", string]
    | ["sendFailed", string]
    | ["gateway", boolean]
    | ["voice", Voice]
    | ["privateCall", PrivateCallState]
    | ["error", string];

export interface Client {
    updateProfileDetails(pronouns: string, bio: string): void;
    emailVerificationStatus(): void;
    requestEmailChange(email: string, currentPassword: string): void;
    confirmEmailChange(email: string, code: string): void;
    uploadAvatar(pngBase64:string):void;
    updateDecorations(avatarFrame: string, profileEffect: string, profileFrame: string, displayNameStyle: string, displayNameFont: string, displayNameColor: string):void;
    setProfileAccent(accent:string):void;
    uploadProfileBanner(pngBase64:string):void;
    removeProfileBanner():void;
    files: Map<string,File>;
    action(name:string, id:string, value:string): void;
    reactionPeople(id:string, emoji:string, loadMissing:boolean): ReactionPerson[];
    attach(key:string,name:string,size:number): void;
    uploadGif(key:string,name:string,size:number): boolean;
    maskedEmail(value: string): string;
    validName(value: string): boolean;
    canCreateServer(name: string, description: string, username: string): boolean;
    canAcceptInvite(input: string): boolean;
    passwordChangeHint(current: string, replacement: string): "" | "shortPassword" | "longPassword";
    accountLimits(): { name: number; description: number; username: number; email: number; invite: number; password: number; minimum: number };
    accountForm(registering: boolean, username: string, email: string, password: string, invite: string): {
        ready: boolean;
        hint: "" | "blankUsername" | "longUsername" | "invalidEmail" | "longEmail" | "shortPassword" | "longPassword";
    };
    canResetPassword(password: string): boolean;
    registerAccount(username: string, email: string, password: string, inviteCode: string): void;
    requestPasswordReset(email: string): void;
    confirmPasswordReset(email: string, code: string, newPassword: string): void;
    resetPasswordWithRecoveryCode(username: string, recoveryCode: string, newPassword: string): void;
    updateProfile(displayName: string, visibility: "online" | "invisible" | "do_not_disturb"): void;
    changePassword(currentPassword: string, newPassword: string): void;
    issueRecoveryCode(currentPassword: string): void;
    restore(): void;
    suspendAccount(): boolean;
    mediaRange(id:string, start:number, end:number, done:(data:Uint8Array|null)=>void):void;
    login(name: string, password: string): void;
    logout(): void;
    selectServer(id: string): void;
    selectChannel(id: string): void;
    older(): void;
    send(text: string, withFiles: boolean): void;
    join(server: string, channel: string): void;
    joinSpace(server: string, channel: string, space: string, room: number): void;
    leave(): void;
}

export default function createClient(options: {
    print(text: string): void;
    printErr(text: string): void;
    failureText: typeof import("./ui/notices.js").failureText;
    onUpdate(...event: Update): void;
}): Promise<Client>;
