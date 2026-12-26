// Match Notices::errorText. Resolve translations when an event arrives, after locale setup.
function actionText(action: string, limitMiB: number) {
    switch (action) {
        case "soundboard": return "Не удалось обновить саундпад";
        case "requestPasswordReset": return "Не удалось запросить сброс пароля";
        case "resetPassword": return "Не удалось сбросить пароль";
        case "sendReport": return "Не удалось отправить логи админу";
        case "history failed": return "Не удалось загрузить сообщения";
        case "send failed": return "Не удалось отправить сообщение";
        case "refused": return "Не удалось отправить сообщение";
        case "too fast": return "Вы отправляете сообщения слишком часто";
        case "edit failed": return "Не удалось изменить сообщение";
        case "delete failed": return "Не удалось удалить сообщение";
        case "upload failed": return "Не удалось загрузить файл";
        case "upload too large": return "Размер файлов не должен превышать %1".replace("%1", "%1 МБ".replace("%1", String(limitMiB)));
        case "upload quota": return "Место для ваших загруженных файлов закончилось";
        case "download failed": return "Не удалось скачать файл";
        case "block failed": return "Не удалось изменить блокировку";
        case "react failed": return "Не удалось изменить реакцию";
        case "gif failed": return "Не удалось изменить список сохранённых GIF";
        case "browse failed": return "Не удалось загрузить сообщения";
        case "pin failed": return "Не удалось изменить закреплённое сообщение";
        case "gifs full": return "У вас уже сохранено 1000 GIF";
        case "group failed": return "Не удалось изменить групповую переписку";
        case "clear history failed": return "Не удалось очистить историю. Попробуйте ещё раз.";
        case "uploadProfileBanner": return "Не удалось загрузить изображение баннера";
        case "removeProfileBanner": return "Не удалось удалить изображение баннера";
        case "updateProfileDetails": return "Не удалось обновить данные профиля";
        case "updateProfile": return "Не удалось изменить отображаемое имя";
        case "updateServerTag": return "Не удалось обновить тег сервера";
        case "unlinkTelegram": return "Не удалось отвязать Telegram";
        case "uploadAvatar": return "Не удалось загрузить аватар";
        case "issueRecoveryCode": return "Не удалось создать код восстановления";
        case "requestEmailChange": return "Не удалось отправить код на электронную почту";
        case "confirmEmailChange": return "Не удалось подтвердить адрес электронной почты";
        default: return "";
    }
}

function reasonText(code: string, message: string, status: number, fault: string) {
    switch (code) {
        case "log_report_admin_missing": return "Учётная запись админа не найдена. Экспортируйте логи и свяжитесь с поддержкой.";
        case "log_report_admin_blocked": return "Админ заблокирован. Разблокируйте его перед отправкой логов.";
        case "log_report_description_too_long": return "Описание проблемы слишком длинное. Сократите его и повторите отправку.";
        case "log_report_busy": return "Логи уже отправляются. Дождитесь завершения.";
        case "file_unreadable": return "Не удалось прочитать файл. Проверьте, что он существует и у вас есть доступ к нему.";
        case "log_report_invalid": return "Архив журналов не прошел проверку. Сохраните ZIP заново и повторите отправку.";
    }
    if (message) return message;
    switch (code) {
        case "invite_required": return "Дневной лимит открытой регистрации исчерпан. Для регистрации нужен код приглашения.";
        case "log_report_too_large": return "Архив логов слишком большой. Экспортируйте логи и свяжитесь с поддержкой.";
        case "request_timeout": return "Время ожидания ответа истекло. Проверьте соединение и повторите попытку.";
        case "host_not_found": return "Не удалось найти адрес сервера. Проверьте соединение и адрес сервера.";
        case "connection_refused": return "Сервер отклонил подключение. Повторите позже.";
        case "secure_connection_failed": return "Не удалось установить защищённое соединение. Проверьте дату и время на устройстве.";
        case "file_write_failed": return "Не удалось сохранить файл. Проверьте права доступа и свободное место на диске.";
        case "client_busy": return "Приложение занято обработкой ответов сервера. Подождите немного и повторите попытку.";
    }
    switch (status) {
        case 413: return "Файл превышает допустимый размер на сервере. Выберите файл поменьше.";
        case 415: return "Этот тип файла не поддерживается. Выберите другой файл.";
        case 429: return "Слишком много запросов. Подождите немного и повторите попытку.";
    }
    switch (fault) {
        case "offline": return "Не удалось связаться с сервером. Проверьте соединение и повторите попытку.";
        case "unauthorized": return "Сеанс завершён. Войдите снова.";
        case "forbidden": return "У вас нет прав на это действие.";
        case "not found": return "Этот объект больше недоступен. Обновите данные и повторите попытку.";
        case "conflict": return "Данные изменились или конфликтуют с существующими. Обновите их и проверьте введённые значения.";
        case "refused": return "Сервер отклонил действие. Проверьте введённые данные и права доступа.";
        case "server failed": return "Сервер временно недоступен. Повторите позже.";
        case "not JSON":
        case "malformed": return "Не удалось разобрать ответ сервера. Повторите позже.";
        default: return "";
    }
}

export function failureText(code: string, message: string, status: number, fault: string,
                            action = "", limitMiB = 0): string {
    if (action === "login" && fault === "unauthorized" && !message)
        return "Неверное имя пользователя или пароль.";
    const title = actionText(action, limitMiB);
    const reason = reasonText(code, message, status, fault);
    if (!title || !reason) return title || reason;
    return title + (title.endsWith(".") ? " " : ": ") + reason;
}
