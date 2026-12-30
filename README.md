# Finance Bot

GRID TRADING or INDICATOR TRADING SYSTEMS

Also the Spring Java module's class responsibilities, authentication flows, worker
sessions, and API routes are documented in
[spring-java/CLASS_GUIDE.md](spring-java/CLASS_GUIDE.md).

## Password reset email

Password reset codes are sent through SMTP. Configure `MAIL_HOST`, `MAIL_PORT`,
`MAIL_USERNAME`, `MAIL_PASSWORD`, `MAIL_FROM`, `MAIL_SMTP_AUTH`, and
`MAIL_SMTP_STARTTLS` for the `app` service before enabling this flow in
production. Codes expire after 10 minutes, are limited to five attempts, and
are rate-limited per account.

For Gmail, use `smtp.gmail.com` on port `587`, set `MAIL_USERNAME` and
`MAIL_FROM` to the Gmail account address, and set `MAIL_PASSWORD` to a Google
App Password (not the account password). App Passwords require 2-Step
Verification to be enabled on the Google account.
