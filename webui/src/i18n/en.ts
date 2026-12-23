import type { MsgKey } from "./zh";

/**
 * 英文词典。
 *
 * 类型写成 Record<MsgKey, string> 而不是 `as const`：这样 zh.ts 里加了键而这里
 * 没跟上时，`tsc --noEmit` 会直接报错，漏译不可能进到构建产物里。
 *
 * 措辞尽量沿用桌面客户端 DataSafeboxClientQT/translations/qml_zh_cn.ts 里已有的
 * 英文原文（那份 .ts 的源语言就是英文），保证两端术语一致：
 * Security Domain / Security Domain Instance / Visible User / Pickup Code…
 * 新补的条目按同样的风格走。
 */
export const en: Record<MsgKey, string> = {
  // ---- 应用级 ----
  "app.title": "DataSafeBox",
  "app.consoleTitle": "DataSafeBox",

  // ---- 通用 ----
  "common.ok": "OK",
  "common.cancel": "Cancel",
  "common.confirm": "Confirm",
  "common.save": "Save",
  "common.edit": "Edit",
  "common.delete": "Delete",
  "common.remove": "Remove",
  "common.close": "Close",
  "common.refresh": "Refresh",
  "common.loading": "Loading…",
  "common.processing": "Processing…",
  "common.permanent": "Permanent",
  "common.none": "None",
  "common.unknown": "Unknown",
  "common.copy": "Copy",
  "common.copied": "Copied",
  "common.search": "Search",
  "common.select": "Select",
  "common.add": "Add",
  "common.back": "Back",
  "common.retry": "Retry",
  "common.yes": "Yes",
  "common.no": "No",

  // ---- 状态文案 ----
  "status.normal": "Normal",
  "status.running": "Running",
  "status.closed": "Closed",
  "status.createFailed": "Creation Failed",
  "status.pending": "Pending Review",
  "status.approved": "Authorized",
  "status.rejected": "Rejected",
  "status.ended": "Ended",
  "status.paused": "Paused",
  "status.expired": "Expired",
  "status.suspended": "Suspended",
  "status.unknown": "Unknown status ({code})",

  // ---- 费用承担方 ----
  "payer.free": "No Payment Required",
  "payer.user": "User",
  "payer.creator": "Creator",

  // ---- 数据盘位置 ----
  "locality.notOnThisMachine":
    "This instance's data disk is not on this machine. Please operate from the machine holding the disk.",
  "locality.deviceMissing":
    "This instance's data disk is not connected. Please attach the disk and try again.",

  // ---- 传输阶段 ----
  "stage.creatingRoom": "Requesting pickup code",
  "stage.waitingPeer": "Waiting for peer",
  "stage.connecting": "Connecting",
  "stage.transferring": "Transferring",
  "stage.finished": "Ended",

  // ---- 传输流水 ----
  "transferStatus.transferring": "Transferring",
  "transferStatus.completed": "Transfer Complete",
  "transferStatus.failed": "Transfer Failed",
  "transferStatus.canceled": "Canceled",
  "transferStatus.unknown": "Unknown",
  "transferDirection.send": "Send",
  "transferDirection.receive": "Receive",

  // ---- 内核事件类型 ----
  "event.fileAccessDenied": "In-domain file access denied",
  "event.exfiltrationDenied": "Data exfiltration denied",
  "event.networkDenied": "Network access denied",
  "event.ipcDenied": "IPC denied",
  "event.ptraceDenied": "ptrace denied",
  "event.unknown": "Type {type}",

  // ---- 侧边栏与导航 ----
  "nav.createDomain": "Create Security Domain",
  "nav.domains": "Security Domain",
  "nav.archived": "Archive",
  "nav.instances": "Domain Instance",
  "nav.fileTransfer": "File Transfer",
  "nav.userInfo": "User Info",
  "nav.myBills": "My Bills",
  "nav.messages": "Message",
  "nav.viewDocs": "View Documentation",
  "nav.settings": "Settings",
  "nav.about": "About",
  "nav.logout": "Logout",
  "nav.notLoggedIn": "Not signed in",

  // ---- 设置页 ----
  "settings.title": "Settings",
  "settings.language": "Language",
  "settings.interfaceLanguage": "Interface Language:",
  "settings.languageHint": "Takes effect immediately. Your choice is saved in this browser.",

  // ---- 关于页 ----
  "about.title": "About",
  "about.version": "Current Version: {version}",
  "about.userAgreement": "User Agreement",
  "about.versionHistory": "Version History",
  "about.copyright": "Copyright © Beijing YeeZTech Co., Ltd. All Rights Reserved",
  "about.icp": "Beijing Public Network Security No. 11010802038645 | Beijing ICP License No. 20022436-3 | Beijing EDI License No. B2-20220639",
  "about.blockchainRecord": "Blockchain Filing No. 1101082276223860002X",

  // ---- 登录页 ----
  "login.redirecting": "Redirecting to the login page…",
  "login.retry": "Retry",

  // ---- 欠费提示条 ----
  "arrears.pausedBefore":
    "Your account has been suspended and the related functions are unavailable. Please recharge in ",
  "arrears.pausedAfter": " as soon as possible to ensure business continuity.",
  "arrears.arrearsBefore":
    "Your account is in arrears and related services will be suspended soon. Please recharge in ",
  "arrears.arrearsAfter": " as soon as possible to ensure business continuity.",
  "arrears.billLink": "My Bills",

  // ---- 添加可见用户弹窗 ----
  "visibleUser.addTitle": "Add Visible User",
  "visibleUser.dianshuIdLabel": "Dianshu ID:",
  "visibleUser.accountPlaceholder": "Please enter the other party's Dianshu ID to add as visible user",
  "visibleUser.whatIsDianshuId": "What is Dianshu ID?",
  "visibleUser.verifying": "Verifying…",
  "visibleUser.cannotAddSelf": "You cannot add yourself as a visible user",
  "visibleUser.alreadyInList": "This Dianshu ID is already in the list",

  // ---- 磁盘选择器 ----
  "diskPicker.title": "Select Disk Partition",
  "diskPicker.formatWarning":
    "Creating an instance formats the selected partition as a LUKS encrypted disk. Existing data cannot be recovered.",
  "diskPicker.empty": "No block device available",
  "diskPicker.noFilesystem": "No filesystem",
  "diskPicker.removable": "Removable",
  "diskPicker.eligible": "Available",

  // ---- 服务端文件选择器 ----
  "filePicker.selectFile": "Select File",
  "filePicker.selectDirectory": "Select Folder",
  "filePicker.pathPlaceholder": "Type an absolute folder or file path and press Enter",
  "filePicker.go": "Go",
  "filePicker.parent": "Up",
  "filePicker.showHidden": "Show hidden files",
  "filePicker.truncated":
    "Too many entries in this directory; only the first {limit} are shown. Use the path bar above to navigate directly.",
  "filePicker.emptyDirectory": "Nothing to select here",
  "filePicker.symlink": "link",
  "filePicker.willUseDirectory": "Directory to use: ",
  "filePicker.selected": "Selected: ",
  "filePicker.nothingSelected": "(nothing selected)",
  "filePicker.hintFile":
    "Double-click a folder to enter, single-click a file to select, or type a complete file path. You are browsing files on the host running the DataSafeBox service.",
  "filePicker.hintDirectory":
    "Double-click a folder to enter. You are browsing files on the host running the DataSafeBox service.",

  // ---- 通用（续）----
  "common.actions": "Actions",
  "common.status": "Status",
  "common.size": "Size",

  // ---- 消息中心 ----
  "messages.filterAll": "All",
  "messages.filterUnread": "Unread",
  "messages.markAllRead": "Mark All Read",
  "messages.empty": "No messages",
  "messages.emptyUnread": "No unread messages",
  "messages.deleteTitle": "Delete Message",
  "messages.deleteConfirm": "This cannot be undone. Delete this message?",

  // ---- 创建安全域 ----
  "domainCreate.nameLabel": "Name:",
  "domainCreate.namePlaceholder": "Please enter security domain name",
  "domainCreate.nameLengthError": "Name must be between 2 and 32 characters",
  "domainCreate.nameCharsError":
    "Name contains illegal characters, only Chinese, English, numbers, _ and - are supported",
  "domainCreate.payerLabel": "Cost Bearer:",
  "domainCreate.payerTooltip":
    "Creating a security domain instance will incur fees (1 CNY/GB·Month). The fees can be borne by the security domain creator or the instance user.",
  "domainCreate.visibleUsersLabel": "Visible Users:",
  "domainCreate.colAccount": "Account",
  "domainCreate.colName": "Name",
  "domainCreate.descriptionLabel": "Description:",
  "domainCreate.descriptionPlaceholder":
    "Please describe the security domain's purpose so other users can understand it.",
  "domainCreate.submitting": "Creating…",

  // ---- 实例化安全域 ----
  "instanceCreate.title": "Instantiate Security Domain",
  "instanceCreate.domainLabel": "Security Domain:",
  "instanceCreate.nameLabel": "Instance Name:",
  "instanceCreate.namePlaceholder": "Please enter an instance name",
  "instanceCreate.diskLabel": "Instance Disk Partition:",
  "instanceCreate.diskPlaceholder": "Please select a disk partition",
  "instanceCreate.selectDisk": "Select Disk",
  "instanceCreate.expireLabel": "Authorization Period:",
  "instanceCreate.expireHint": "Valid until 23:59:59 (UTC+8) on that day",
  "instanceCreate.whitelistLabel": "Process Whitelist:",
  "instanceCreate.whitelistUnset": "Not selected (can be added later)",
  "instanceCreate.addProcess": "Add Process",
  "instanceCreate.hint":
    "Only whitelisted programs can access data inside the instance. Once you pick a main program, its dynamic library dependencies are resolved and whitelisted automatically. The selected disk partition will be formatted as an encrypted disk and existing data cannot be recovered.",
  "instanceCreate.pickMainProgram": "Select Main Program",
  "instanceCreate.submit": "Submit Application",
  "instanceCreate.submitting": "Submitting…",

  // ---- 文件传输 ----
  "transfer.pickAndSend": "Send File",
  "transfer.pickTitle": "Select File to Send",
  "transfer.pickupCode": "Pickup Code",
  /** 命令行里的占位参数，与上面的列头文案分开：命令里要的是 CLI 写法。 */
  "transfer.pickupCodeArg": "pickup-code",
  "transfer.copyRecvCommand": "Copy Command",
  "transfer.cancel": "Cancel Transfer",
  "transfer.introSealed": "Pick a",
  "transfer.introPickup":
    "encrypted file on this machine (the host running the DataSafeBox service). A 6-digit pickup code is generated; the recipient runs",
  "transfer.introRecv": "on their own machine to collect it.",
  "transfer.introP2p":
    "File content is transferred peer-to-peer and never passes through the server. The pickup code is valid for 1 hour and can be used only once.",
  "transfer.introBackground":
    "Transfers run in the background: closing this page does not interrupt them, and returning here reattaches to any transfer still in progress.",
  "transfer.introReceiveHere":
    "It works the other way round too: files sent to you can be collected right here. Click \u201cReceive by Code\u201d above and enter the pickup code \u2014 no need to run dv transfer recv in a terminal.",
  "transfer.receiveByCode": "Receive by Code",
  "transfer.receiveTitle": "Receive a File by Pickup Code",
  "transfer.receiveStart": "Start Receiving",
  "transfer.receiveStarting": "Connecting\u2026",
  "transfer.pickupCodePlaceholder": "6-digit code",
  "transfer.saveDir": "Save To",
  "transfer.saveDirDefault": "Default: the DataSafeBox service home directory",
  "transfer.saveDirTitle": "Select Save Directory",
  "transfer.receiveHint":
    "The pickup code is generated by the DataSafeBox console after \u201cEncrypt file into this security domain\u201d. It is valid for 1 hour and can be used only once. The file lands in the chosen directory on this machine (the host running the DataSafeBox service); an existing file with the same name is never overwritten \u2014 a (1), (2) suffix is appended instead.",
  "transfer.importAfter": "Import into an instance afterwards (optional)",
  "transfer.importAfterNone": "Do not import, just save to this machine",
  "transfer.awaitingFileInfo": "Waiting for the sender\u2019s file info\u2026",
  "transfer.importProgress": "Importing into instance",
  "transfer.importing": "Decrypting and importing\u2026",
  "transfer.imported": "Imported into the instance",
  "transfer.importFailed": "Import failed",
  "transfer.activeHeading": "In Progress ({count})",
  "transfer.noActive": "No active transfers",
  "transfer.recordsHeading": "Transfer Records ({count})",
  "transfer.noRecords": "No transfer records",
  "transfer.colDirection": "Direction",
  "transfer.colFileName": "File Name",
  "transfer.colStartedAt": "Started At",
  "transfer.deleteRecordTitle": "Delete Transfer Record",
  "transfer.deleteRecordConfirm":
    "This only removes the local record; files already transferred are unaffected. Delete it?",

  // ---- 通用（续 2）----
  "common.path": "Path",
  "common.browse": "Browse",
  "common.unknownError": "Unknown error",

  // ---- 审核条目通用列 ----
  "audit.applyCode": "Application No.",
  "audit.applicant": "Applicant",
  "audit.fileCode": "File ID",
  "audit.fileSize": "File Size",

  // ---- 实例详情 ----
  "instance.code": "Instance No.",
  "instance.name": "Name",
  "instance.directoryRoot": "Configured directory (not encrypted)",
  "instance.directoryWarning": "Directory mode provides local trammel access control only, without LUKS encryption at rest. It does not control the NAS server, other clients, preexisting hardlink or mount aliases outside the tree, or raw backing-device access, and does not provide a consistent activation snapshot.",
  "instance.directoryActive": "Local access control active (not an encrypted-device mount)",
  "instance.directoryInactive": "Local access control inactive; restore the original directory/mount and run dv instance start",
  "instance.directoryStart": "Enable local access control for the existing directory only. No encryption, directory creation, or mounting.",
  "instance.directoryDelete": "Release local access control and binding only. The original directory, mount, and all data are retained.",
  "locality.directoryNotLocal": "This directory instance has no local binding; use the machine where it was created",
  "locality.directoryMissing": "The configured directory or its original mount is unavailable; restore it first",
  "instance.diskPartition": "Disk Partition",
  "instance.createdAt": "Created At",
  "instance.appliedAt": "Application Time",
  "instance.expireAt": "Authorization Period",
  "instance.expireAtPlain": "Authorization Period",
  "instance.remainingRuntime": "Remaining Runtime",
  "instance.mountPath": "Mount Path",
  "instance.mountNotApplicable": "N/A (disk not on this machine)",
  "instance.directoryActiveAt": "Local access control active at {path}",
  "instance.mountedAt": "Mounted at {path}",
  "instance.domainCreator": "Security Domain Creator",
  "instance.alreadyExpired": "Expired",
  "instance.remainingDays": "{days} day(s)",
  "instance.notFound": "Instance not found",
  "instance.unknownStatus": "Unknown instance status (code {code})",

  "instance.delete": "Delete Instance",
  "instance.deleteConfirm": "Are you sure you want to delete this security domain instance? This cannot be undone.",
  "instance.deleteConfirmShort": "Delete it?",
  "instance.deleteRunningBefore": "Deleting will unmount and ",
  "instance.deleteRunningDisk": "format the encrypted disk {disk}",
  "instance.deleteRunningAfter": ". Data in the instance cannot be recovered.",
  "instance.deleteRunningConfirm2": "Delete this instance?",
  "instance.deleteApprovedHint":
    "This instance has not been started and its encrypted disk is not yet initialized; deleting it will not affect data on disk {disk}.",
  "instance.deleteCreateFailedHint":
    "This instance was never synced to the server; deleting it only clears the local record and does not affect data on disk {disk}.",
  "instance.deleteFailed": "Delete failed: {reason}",

  "instance.start": "Start Instance",
  "instance.starting": "Starting…",
  "instance.startTitle": "Start Instance",
  "instance.startConfirmBefore": "Starting will unlock disk partition",
  "instance.startConfirmMiddle": "and mount it at",
  "instance.startConfirmAfter": ".",
  "instance.startConfirm2": "Are you sure you want to start this instance?",
  "instance.startFailed": "Failed to start: {reason}",
  "instance.startRemote": "{reason}. Please start this instance from the machine holding the data disk.",
  "instance.approvedHint":
    "This instantiation application has been approved. Click \u201cStart Instance\u201d to unlock and mount the encrypted disk.",
  "instance.isRunning": "Instance is running",
  "instance.waitingRunning": "Waiting for the instance to start…",
  "instance.readOnlyRemote":
    "{reason}. This page is read-only; import, export, whitelist and delete must be performed on the machine holding the data disk.",

  "instance.import": "Import File",
  "instance.importTitle": "Import File",
  "instance.importing": "Importing…",
  "instance.importingWait": "Importing, please wait…",
  "instance.importProgress": "Import Progress",
  "instance.imported": "File imported into the instance",
  "instance.importFailed": "Import failed: {reason}",
  "instance.importHintBefore": "files are decrypted with the security domain private key and written to",
  "instance.importHintAfter": "; other files are written as-is.",
  "instance.pickFileLabel": "Select File",
  "instance.pickImportFile": "Select file to import",
  "instance.noFileSelected": "No file selected",

  "instance.exportSection": "File Export",
  "instance.exportFile": "Export File",
  "instance.exportFileLabel": "File to Export",
  "instance.exportTitle": "Apply to Export File",
  "instance.exportEmpty": "No file export applications",
  "instance.exportSubmitted": "Export request submitted, awaiting review by the security domain creator",
  "instance.pickExportFile": "Select file to export",
  "instance.exportHintBefore": "The file must be located inside the instance mount directory",
  "instance.exportHintAfter":
    ". After submission it requires review by the security domain creator; export applications have no deadline and remain valid once approved, after which the file can be copied or moved out with cp/mv on the server. Do not modify the file after applying.",
  "instance.exportReasonLabel": "Export Reason (Optional)",
  "instance.exportReasonPlaceholder": "Optional: enter export reason, visible to the security domain creator (max 500 characters)",

  "instance.liveStatus": "Live Status",
  "instance.stopped": "Stopped",
  "instance.connecting": "Connecting…",
  "instance.kernelEvents": "Recent kernel interception events ({count})",
  "instance.noKernelEvents": "No interception events",

  "instance.rejectedTitle": "Application Rejected",
  "instance.reapply": "Apply Again",
  "instance.createFailedTitle": "Instance Creation Failed",
  "instance.createFailedHint":
    "This record exists only on this machine and was never synced to the server, so it cannot be reviewed or started. You can recreate it after deleting.",
  "instance.recreate": "Create Again",

  // ---- 应用白名单 ----
  "whitelist.section": "App Whitelist",
  "whitelist.add": "Add Whitelist",
  "whitelist.addTitle": "Add App Whitelist",
  "whitelist.addHint":
    "The program's dynamic library dependencies are resolved and submitted along with it. Requires review by the security domain creator.",
  "whitelist.appName": "App Name",
  "whitelist.empty": "No app whitelist applications",
  "whitelist.detailTitle": "App Whitelist Application Details",
  "whitelist.mainProgramLabel": "Main Program Path",
  "whitelist.noProgramSelected": "No program selected",
  "whitelist.expireOptional": "(optional, leave empty for permanent)",
  "whitelist.removeTitle": "Remove Program",
  "whitelist.removeConfirm":
    "Once removed, the program can no longer access data in the instance, and the kernel whitelist entry is removed as well. Remove it?",
  "whitelist.submitted": "Whitelist request submitted, awaiting review by the security domain creator",
  "whitelist.argsLabel": "Arguments",
  "whitelist.argsOptional": "(optional; without them the grant covers the program path alone)",
  "whitelist.addArg": "Add argument",
  "whitelist.argPlaceholder": "e.g. /opt/infer.py or --batch",
  "whitelist.allowExtraArgs": "Let the process append further arguments",
  "whitelist.argsHint":
    "With arguments, the grant covers only this one command line. Authorizing an " +
    "interpreter by its path alone is far too broad - approving python3 approves every " +
    "script it can be pointed at. Any argument that is an absolute path to an existing " +
    "file also has its content pinned by hash, so swapping the script revokes the grant. " +
    "A relative path cannot be pinned: the kernel has no caller working directory to " +
    "resolve it against.",
  "whitelist.matchMode": "Match mode",
  "whitelist.matchModeExact": "Exact (the command line must match in full)",
  "whitelist.matchModePrefix": "Prefix (further arguments allowed)",
  "whitelist.pickArgFile": "Pick argument file",

  // ---- 通用（续 3）----
  "common.view": "View",
  "common.noData": "No data",

  // ---- 审核（续）----
  "audit.approve": "Approve",
  "audit.reject": "Reject",
  "audit.validUntil": "Authorized Until",
  "audit.belongsToDomain": "Belongs To Security Domain",
  "audit.belongsToInstance": "Instance",
  "audit.fileHash": "File Hash",
  "audit.applyReason": "Application Reason",
  "audit.rejectReason": "Rejection Reason",
  "audit.rejectReasonOptional": "Rejection Reason (Optional)",
  "audit.rejectReasonPlaceholder": "Optional: enter rejection reason (max 500 characters)",

  // ---- 创建安全域（续）----
  "domainCreate.payerPlain": "Fee Payer",
  "domainCreate.visibleUsersPlain": "Visible Users",

  // ---- 实例化安全域（续）----
  "instanceCreate.nameLabelPlain": "Instance Name",

  // ---- 安全域详情 ----
  "domain.code": "Code",
  "domain.gone": "This security domain no longer exists: it may have been deleted, or you are no longer one of its visible users.",
  "domain.creator": "Creator",
  "domain.creatorDianshuId": "Creator Dianshu ID",
  "domain.dianshuId": "Dianshu ID",
  "domain.nickname": "Nickname",
  "domain.closedAt": "Deactivation Time",
  "domain.descriptionPlain": "Description",
  "domain.descriptionPlaceholder": "Enter a description",
  "domain.noDescription": "No description",
  "domain.instanceSize": "Security Domain Instance Size",
  "domain.payerTooltipShort": "Who pays the costs incurred after security domain instantiation",
  "domain.inactiveNotSupported": "Security domain is deactivated, this operation is not supported",
  "domain.onlyCreatorCanRemoveUser": "Only the creator can remove visible users",

  "domain.createInstance": "Create Instance",
  "domain.relatedInstances": "Related Security Domain Instances",
  "domain.whitelistAudits": "App Whitelist Review",
  "domain.exportAudits": "File Export Review",
  "domain.instanceApplyDetail": "Security Domain Instance Application Details",
  "domain.whitelistApply": "App Whitelist Application",
  "domain.whitelistDetail": "App Whitelist Details",
  "domain.whitelistDependencies": "App Whitelist Dependency Files",
  "domain.executableName": "Executable File Name",
  "domain.hash": "Hash Value",
  "domain.exportDetail": "File Export Details",
  "domain.exportedFile": "Files Requested for Export",

  "domain.encryptedFiles": "Encrypted Files",
  "domain.encryptRecordsHint": "Encryption records of this security domain",
  "domain.encryptFile": "Encrypt File",
  "domain.encryptToDomain": "Encrypt Files",
  "domain.encryptCreatorOnly":
    "Encryption can only be performed by the security domain creator. As a user, you only need to receive the encrypted files and import them into a security domain instance to use them normally.",
  "domain.encryptEmpty": "No records yet. Click “Encrypt Files” at the top right to start.",
  "domain.encryptedAt": "Encrypted At",
  "domain.saveDirectory": "Save Directory",
  "domain.encrypting": "Encrypting…",
  "domain.encryptingWait": "Encrypting the file, please wait…",
  "domain.encryptProgress": "Encryption Progress",
  "domain.encryptedBytes": "Encrypted {processed} / {total}",
  "domain.encryptFailed": "Encryption failed: {reason}",
  "domain.encryptFailedShort": "Encryption failed",
  "domain.encryptStreamLost":
    "{reason}. Encryption continues in the background; refresh the page later and check the result in the Encrypted Files list below.",
  "domain.encryptSuccess": "Encryption Successful",
  "domain.encryptSuccessHint":
    "File encryption successful! You can send the encrypted file to the recipient. After importing it into their security domain instance, they will be able to use it normally.",
  "domain.outputPath": "Output Path",
  "domain.outputPathOptional": "(optional, defaults to the source file's directory)",
  "domain.noPathSelected": "No path selected",
  "domain.pickEncryptSource": "Select File to Encrypt",
  "domain.pickEncryptOutDir": "Select Output Directory",

  "domain.sendEncryptedFile": "Send Encrypted File",
  "domain.transferFile": "Transfer File",
  "domain.generatePickupCode": "Generate Code",
  "domain.pickupCodeHint": "Pickup Code (valid for 1 hour, single use)",
  "domain.recvCommandHint": "The recipient runs the following command to complete the file transfer.",
  "domain.transferCloseHint":
    "Closing this dialog does not interrupt the transfer; the pickup code remains usable while valid.",
  "domain.fileToSend": "Unnamed file",

  "domain.deactivate": "Disable This Security Domain",
  "domain.remove": "Remove This Security Domain",
  "domain.removeConfirmTitle": "Remove This Security Domain?",
  "domain.removeConfirmHint":
    "After removal, this security domain will disappear from the list. This operation cannot be undone.",
  "domain.archive": "Archive This Security Domain",
  "domain.restore": "Restore This Security Domain",
  "domain.archiveHint": "Move this security domain to the archive directory; data and features remain unchanged",
  "domain.restoreHint": "Move this security domain back to the security domain directory; original configuration remains unchanged",
  "domain.archived": "Archived successfully",
  "domain.restored": "Restored successfully",

  // ---- 功能介绍引导 ----
  "guide.viewIntro": "View Feature Guide",
  "guide.prev": "Previous",
  "guide.next": "Next",
  "guide.dontShowAgain": "Don't show again",
  "guide.visibleUserList": "Visible User List",
  "guide.instanceList": "Security Domain Instance List",
  "guide.whitelistList": "App Whitelist Review List",
  "guide.exportList": "File Export Review List",
  "guide.step1":
    "Encrypt ordinary files into security-domain-exclusive encrypted files usable only within this domain's instances. Once encrypted, they can be transferred directly to domain users, keeping files secure and controlled during transfer and use.",
  "guide.step2":
    "Click the button to create a security domain instance. An instance is the domain's encrypted storage space on a device; after creation it must be reviewed and authorized by the domain creator before it can be mounted and used.",
  "guide.step3":
    "Manage who can view this security domain. Added users can view the domain and apply for instances; the creator can add or remove visible users anytime.",
  "guide.step4":
    "Shows every instance requested by domain users under this security domain, including instance details, running state and storage. The domain creator can review applications here and manage the full instance lifecycle.",
  "guide.step5":
    "Review process/application whitelist requests submitted by domain users. Once approved, the process or application can run and read/write files inside domain instances; non-whitelisted applications cannot access encrypted data in the instance.",
  "guide.step6":
    "Review file export requests submitted by domain users; the creator can approve or reject them. Only approved files can be exported outside the instance per the authorization policy, keeping data secure and controlled.",
  "guide.instanceStatusLegend": "Instance status legend:",
  "guide.legendPending": "Pending Review: the domain user has submitted an instance application awaiting the creator's review",
  "guide.legendApproved": "Authorized: the application is approved and the instance is ready to start",
  "guide.legendRunning": "Running: the instance has started and is in use",
  "guide.legendRejected": "Rejected: the instance application was not approved",
  "guide.legendEnded": "Ended: the instance has stopped running",

  // ---- 请求层错误 ----
  "error.timeout": "Request timed out after {seconds}s. The service may be busy.",
  "error.network": "Network error: cannot reach the service.",
  "error.nonJson": "The service returned a non-JSON response (HTTP {status})",
  "error.requestFailed": "Request failed (HTTP {status})",
  "error.actionFailed": "Operation failed",
  "error.jobResultParse": "Failed to parse the job result",
  "error.transferResultParse": "Failed to parse the transfer result",
  "error.progressStreamLost": "Progress connection lost",
};
