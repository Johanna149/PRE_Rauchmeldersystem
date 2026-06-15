using Microsoft.EntityFrameworkCore;
using RauchmelderServer;
using RauchmelderServer.Models;

var builder = WebApplication.CreateBuilder(args);

builder.Services.AddCors(options =>
{
    options.AddPolicy("AllowAll",
        policy =>
        {
            policy.AllowAnyOrigin()
                  .AllowAnyHeader()
                  .AllowAnyMethod();
        });
});



// Lauscht auf allen Netzwerk-Interfaces, nicht nur localhost
builder.WebHost.UseUrls("http://0.0.0.0:5297");

// Add services to the container.
builder.Services.AddDbContext<SensorDbContext>(options =>
    options.UseNpgsql(
        "Host=localhost;Port=5432;Database=rauchmelder;Username=admin;Password=geheim"));
builder.Services.AddControllers();
builder.Services.AddEndpointsApiExplorer();
builder.Services.AddSwaggerGen();

var app = builder.Build();
app.UseCors("AllowAll");

// Configure the HTTP request pipeline.
if (app.Environment.IsDevelopment())
{
    app.UseSwagger();
    app.UseSwaggerUI();
}

app.UseAuthorization();
app.UseDefaultFiles();
app.UseStaticFiles();

// API Endpunkte für Sensor-Daten
app.MapPost("/api/sensor-data", async (SensorData data, SensorDbContext db) =>
{
    // Ignoriere eine mitgesendete Id, erzwinge Neu-Anlage
    data.Id = 0;
    data.Timestamp = DateTime.UtcNow;
    db.SensorData.Add(data);
    await db.SaveChangesAsync();
    return Results.Created($"/api/sensor-data/{data.Id}", data);
});

app.MapGet("/api/sensor-data", async (SensorDbContext db) =>
{
    var sensorData = await db.SensorData.OrderByDescending(s => s.Timestamp).ToListAsync();
    return Results.Ok(sensorData);
});

// Debug: Anzahl der gespeicherten Einträge
app.MapGet("/api/sensor-data/count", async (SensorDbContext db) =>
{
    var cnt = await db.SensorData.CountAsync();
    return Results.Ok(new { count = cnt });
});

// Debug: Füge Test-Einträge hinzu (nur zum Testen)
app.MapPost("/api/sensor-data/add-samples", async (SensorDbContext db) =>
{
    var now = DateTime.UtcNow;
    var list = new List<SensorData>
    {
        new SensorData{ DeviceId = "test", AdcRaw = 100, Voltage = 450, Vout = 0.5f, Rs = 1.1f, Ratio = 4.2f, Timestamp = now },
        new SensorData{ DeviceId = "test", AdcRaw = 110, Voltage = 455, Vout = 0.55f, Rs = 1.15f, Ratio = 4.3f, Timestamp = now.AddSeconds(1) },
        new SensorData{ DeviceId = "test", AdcRaw = 120, Voltage = 460, Vout = 0.6f, Rs = 1.2f, Ratio = 4.4f, Timestamp = now.AddSeconds(2) }
    };

    db.SensorData.AddRange(list);
    await db.SaveChangesAsync();
    return Results.Created("/api/sensor-data/sample", list);
});

app.MapGet("/api/sensor-data/{id}", async (int id, SensorDbContext db) =>
{
    var sensorData = await db.SensorData.FindAsync(id);
    return sensorData is not null ? Results.Ok(sensorData) : Results.NotFound();
});

app.MapDelete("/api/sensor-data/{id}", async (int id, SensorDbContext db) =>
{
    var sensorData = await db.SensorData.FindAsync(id);
    if (sensorData is null)
    {
        return Results.NotFound();
    }

    db.SensorData.Remove(sensorData);
    await db.SaveChangesAsync();
    return Results.NoContent();
});

// Erstelle Datenbank falls nicht vorhanden
using (var scope = app.Services.CreateScope())
{
    var db = scope.ServiceProvider.GetRequiredService<SensorDbContext>();
    db.Database.EnsureCreated();
}

// Erstelle Datenbank falls nicht vorhanden
using (var scope = app.Services.CreateScope())
{
    var db = scope.ServiceProvider.GetRequiredService<SensorDbContext>();
    db.Database.EnsureCreated();
}

app.Run();
