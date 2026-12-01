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


#=============================================================================.
# Modtag pakken===============================================================
#=============================================================================.

#* Modtag en pakke målinger fra NodeMCU'en
#* @post /maalinger
function(req, res, location = "ukendt", measured_at = NULL, distance_cm = NULL) {
  
  print("JSON modtaget")
  print(req$postBody)
  # 1) Lav en tabel med én række pr. måling.
  #    'timestamp' udfylder MySQL selv (tidspunktet hvor rækken kommer ind).
  data <- data.frame(
    location    = location,
    distance_cm = as.numeric(distance_cm),   # null fra NodeMCU bliver til NA -> NULL i MySQL
    measured_at = as.numeric(measured_at)    # millisekunder siden 1970
  )
  
  # 2) Gem i databasen
  con <- dbConnect(MariaDB(),
                   dbname   = Sys.getenv("DB_NAVN"),
                   user     = Sys.getenv("DB_BRUGER"),
                   password = Sys.getenv("DB_KODE"),
                   host     = "localhost")
  on.exit(dbDisconnect(con))

  dbAppendTable(con, "scans", data)

  list(ok = TRUE, antal = nrow(data))
  
  
}
