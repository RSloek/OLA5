# =====================================================================
#  MODTAGER: tager imod målinger fra NodeMCU'en og gemmer dem i MySQL
#  Kører på AWS-serveren. Startes med:  Rscript start_modtager.R
#
#  Kodeord og nøgler ligger IKKE her, men i filen ~/.Renviron på
#  serveren, så de ikke kommer med på GitHub.
# =====================================================================

library(plumber)
library(DBI)
library(RMariaDB)

API_NOEGLE <- Sys.getenv("API_NOEGLE")

#* Test om modtageren kører
#* @get /test
function() {
  list(ok = TRUE, tid = format(Sys.time(), "%Y-%m-%d %H:%M:%S"))
}

#* Modtag en pakke målinger fra NodeMCU'en
#* @post /maalinger
function(req, res, location = "ukendt", measured_at = NULL, distance_cm = NULL) {

  # 1) Kun den, der kender nøglen, må sende data
  if (!identical(req$HTTP_X_API_KEY, API_NOEGLE)) {
    res$status <- 401
    return(list(ok = FALSE, fejl = "Forkert eller manglende API-nøgle"))
  }

  # 2) Tjek at der faktisk er målinger med
  if (length(measured_at) == 0 || length(measured_at) != length(distance_cm)) {
    res$status <- 400
    return(list(ok = FALSE, fejl = "measured_at og distance_cm skal have samme længde"))
  }

  # 3) Lav en tabel med én række pr. måling.
  #    'timestamp' udfylder MySQL selv (tidspunktet hvor rækken kommer ind).
  data <- data.frame(
    location    = location,
    distance_cm = as.numeric(distance_cm),   # null fra NodeMCU bliver til NA -> NULL i MySQL
    measured_at = as.numeric(measured_at)    # millisekunder siden 1970
  )

  # 4) Gem i databasen
  con <- dbConnect(MariaDB(),
                   dbname   = Sys.getenv("DB_NAVN"),
                   user     = Sys.getenv("DB_BRUGER"),
                   password = Sys.getenv("DB_KODE"),
                   host     = "localhost")
  on.exit(dbDisconnect(con))

  dbAppendTable(con, "scans", data)

  list(ok = TRUE, antal = nrow(data))
}
