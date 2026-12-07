// Major country capitals for globe magnetic snap (lat, lon, name).
// Included at file scope from world_radio_screen.cpp.

namespace platform {
namespace capitals {

struct Capital {
    float lat;
    float lon;
    const char* name;
};

// ~90 capitals spanning every inhabited region. Sorted roughly west→east.
inline constexpr Capital kCapitals[] = {
    {4.71f, -74.07f, "Bogota"},       {-15.79f, -47.88f, "Brasilia"},
    {-34.60f, -58.38f, "Buenos Aires"}, {18.47f, -69.90f, "Santo Domingo"},
    {23.11f, -82.37f, "Havana"},      {19.43f, -99.13f, "Mexico City"},
    {45.42f, -75.70f, "Ottawa"},      {38.90f, -77.04f, "Washington"},
    {18.00f, -76.79f, "Kingston"},    {10.49f, -66.88f, "Caracas"},
    {-12.05f, -77.04f, "Lima"},       {-33.45f, -70.67f, "Santiago"},
    {9.93f, -84.09f, "San Jose"},     {8.98f, -79.52f, "Panama City"},
    {14.63f, -90.51f, "Guatemala"},   {13.69f, -89.19f, "San Salvador"},
    {14.08f, -87.21f, "Tegucigalpa"}, {12.14f, -86.25f, "Managua"},
    {-0.18f, -78.47f, "Quito"},       {-16.50f, -68.15f, "La Paz"},
    {-25.30f, -57.63f, "Asuncion"},   {-34.90f, -56.16f, "Montevideo"},
    {6.52f, 3.38f, "Lagos"},          {5.56f, -0.20f, "Accra"},
    {14.69f, -17.45f, "Dakar"},       {12.64f, -8.00f, "Bamako"},
    {13.51f, 2.11f, "Niamey"},        {12.37f, -1.53f, "Ouagadougou"},
    {6.37f, 2.42f, "Porto-Novo"},     {9.08f, 7.40f, "Abuja"},
    {6.13f, 1.22f, "Lome"},           {4.05f, 9.71f, "Yaounde"},
    {0.35f, 32.58f, "Kampala"},       {-1.29f, 36.82f, "Nairobi"},
    {-6.16f, 35.75f, "Dodoma"},       {-15.39f, 28.32f, "Lusaka"},
    {-17.83f, 31.05f, "Harare"},      {-25.97f, 32.57f, "Maputo"},
    {-24.65f, 25.91f, "Gaborone"},    {-22.56f, 17.08f, "Windhoek"},
    {-25.75f, 28.19f, "Pretoria"},    {-29.31f, 27.48f, "Maseru"},
    {-26.31f, 31.14f, "Mbabane"},     {15.50f, 32.56f, "Khartoum"},
    {9.02f, 38.75f, "Addis Ababa"},   {11.59f, 43.14f, "Djibouti"},
    {2.05f, 45.34f, "Mogadishu"},     {-18.91f, 47.52f, "Antananarivo"},
    {30.04f, 31.24f, "Cairo"},        {36.81f, 10.18f, "Tunis"},
    {36.75f, 3.06f, "Algiers"},       {33.97f, -6.85f, "Rabat"},
    {32.89f, 13.19f, "Tripoli"},      {15.34f, 44.21f, "Sanaa"},
    {24.71f, 46.68f, "Riyadh"},       {25.29f, 51.53f, "Doha"},
    {24.45f, 54.38f, "Abu Dhabi"},    {23.59f, 58.38f, "Muscat"},
    {29.38f, 47.98f, "Kuwait City"},  {26.22f, 50.58f, "Manama"},
    {33.31f, 44.37f, "Baghdad"},       {35.69f, 51.39f, "Tehran"},
    {34.53f, 69.17f, "Kabul"},        {33.68f, 73.05f, "Islamabad"},
    {28.61f, 77.21f, "New Delhi"},    {27.70f, 85.32f, "Kathmandu"},
    {23.81f, 90.41f, "Dhaka"},        {19.75f, 96.13f, "Naypyidaw"},
    {13.76f, 100.50f, "Bangkok"},     {21.03f, 105.85f, "Hanoi"},
    {11.56f, 104.92f, "Phnom Penh"},  {17.98f, 102.63f, "Vientiane"},
    {1.35f, 103.82f, "Singapore"},    {3.14f, 101.69f, "Kuala Lumpur"},
    {-6.21f, 106.85f, "Jakarta"},     {14.60f, 120.98f, "Manila"},
    {-35.28f, 149.13f, "Canberra"},   {-41.29f, 174.78f, "Wellington"},
    {35.68f, 139.69f, "Tokyo"},       {37.57f, 126.98f, "Seoul"},
    {39.90f, 116.41f, "Beijing"},     {47.92f, 106.92f, "Ulaanbaatar"},
    {55.76f, 37.62f, "Moscow"},       {50.45f, 30.52f, "Kyiv"},
    {52.23f, 21.01f, "Warsaw"},       {50.08f, 14.44f, "Prague"},
    {47.50f, 19.04f, "Budapest"},     {48.21f, 16.37f, "Vienna"},
    {52.52f, 13.40f, "Berlin"},       {48.86f, 2.35f, "Paris"},
    {51.51f, -0.13f, "London"},       {53.35f, -6.26f, "Dublin"},
    {40.42f, -3.70f, "Madrid"},       {38.72f, -9.14f, "Lisbon"},
    {41.90f, 12.50f, "Rome"},         {37.98f, 23.73f, "Athens"},
    {41.01f, 28.98f, "Istanbul"},     {39.93f, 32.86f, "Ankara"},
    {59.33f, 18.07f, "Stockholm"},    {60.17f, 24.94f, "Helsinki"},
    {59.91f, 10.75f, "Oslo"},         {55.68f, 12.57f, "Copenhagen"},
    {52.37f, 4.89f, "Amsterdam"},     {50.85f, 4.35f, "Brussels"},
    {46.95f, 7.45f, "Bern"},          {64.15f, -21.94f, "Reykjavik"},
    {-33.92f, 18.42f, "Cape Town"},   {31.95f, 35.93f, "Amman"},
    {33.89f, 35.50f, "Beirut"},       {31.77f, 35.21f, "Jerusalem"},
    {41.72f, 44.79f, "Tbilisi"},      {40.18f, 44.51f, "Yerevan"},
    {40.41f, 49.87f, "Baku"},         {41.30f, 69.25f, "Tashkent"},
    {43.24f, 76.91f, "Almaty"},       {42.87f, 74.59f, "Bishkek"},
};

inline constexpr int kCapitalCount = static_cast<int>(sizeof(kCapitals) / sizeof(kCapitals[0]));

} // namespace capitals
} // namespace platform
