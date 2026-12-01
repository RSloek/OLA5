


library(DBI)
library(RMariaDB)

con <- dbConnect(MariaDB(),
                 host     = "127.0.0.1",
                 port     = 3307,
                 user     = "rasmus",
                 password = "Kg44lzrutik#",
                 dbname   = "Measurements")

fra <- as.numeric(as.POSIXct("2026-12-01 14:35:00", tz = "Europe/Copenhagen")) * 1000
til <- as.numeric(as.POSIXct("2026-12-01 14:36:00", tz = "Europe/Copenhagen")) * 1000

#"2026-12-01 14:35:00"
#"2026-12-01 14:36:00"

scans <- dbGetQuery(con, sprintf(
  "SELECT * FROM scans WHERE measured_at BETWEEN %.0f AND %.0f", fra, til))

dbDisconnect(con)

head(scans)



library(ggplot2)

# measured_at (millisekunder) → rigtig dansk tid
scans$tid <- as.POSIXct(scans$measured_at / 1000, origin = "1970-01-01",
                        tz = "Europe/Copenhagen")

# Fjern ugyldige målinger (-1 eller NULL)
scans <- subset(scans, !is.na(distance_cm) & distance_cm > 0)


# 1) Er punktet under 110 cm? (TRUE = noget foran sensoren)
under <- scans$distance_cm < 110

# 2) Find grupper af punkter i træk med samme værdi
grupper <- rle(under)

# 3) Tæl de grupper, der er "under" og mindst 2 punkter lange
er_person <- grupper$values & grupper$lengths >= 2
antal_personer <- sum(er_person)
antal_personer

# Find start og slut for hver person
slut  <- cumsum(grupper$lengths)
start <- slut - grupper$lengths + 1
personer <- data.frame(start = scans$tid[start[er_person]],
                       slut  = scans$tid[slut[er_person]])

ggplot(scans, aes(x = tid, y = distance_cm)) +
  geom_rect(data = personer, inherit.aes = FALSE,
            aes(xmin = start, xmax = slut, ymin = -Inf, ymax = Inf),
            fill = "#F2A541", alpha = 0.3) +
  geom_hline(yintercept = 110, linetype = "dashed", color = "grey40") +
  geom_line(color = "grey60") +
  geom_point(color = "#0b84d6", size = 1.5) +
  labs(title = paste("Sensoren registrerede", antal_personer, "personer på ét minut"),
       subtitle = "Målt afstand fra HC-SR04, 1. december 2026 kl. 14:35–14:36. Orange felt = registreret person (mindst 2 målinger under 110 cm)",
       x = "Tidspunkt", y = "Afstand (cm)") +
  theme_minimal()





