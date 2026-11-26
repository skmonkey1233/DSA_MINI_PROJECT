# Future integration plan

## Live weather

Keep `WeatherForecast` as the project’s internal format. Add a small adapter that fetches a district or latitude/longitude forecast, validates it, and updates `weather_forecasts.csv` or a database. Retain the CSV fallback when the API, key, or network is unavailable.

For an India-focused deployment, prefer an approved IMD or government-weather integration where access is available. Record the source, issue time, forecast window, rainfall, temperature, humidity, and confidence.

## IoT soil sensors

Replace manual readings with a sensor gateway that sends field ID, timestamp, soil moisture, battery status, and sensor health. Reject readings outside 0–100% and keep the newest timestamp per field, as Phase 3 already does.

## Pump and valve control

Use the Phase 7 allocation as an approved task list for a controller. The controller should confirm source level, power availability, and valve status before starting; stop after the allocated volume or run time; and log completion/failure. Manual override must always be available.

## Farmer communication

Expose Phase 9’s report through a simple mobile/web interface and send short SMS, voice, or WhatsApp alerts in regional languages. Alerts should state the field, recommended time, water amount, and reason for priority.

## Data persistence and security

Move CSV inputs to a database only after the project flow is stable. Keep timestamps, audit logs, user access controls, backups, and explicit farmer consent for location- or field-level data.
